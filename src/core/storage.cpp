#include "fl/storage.hpp"
#include "fl/model.hpp"
#include <wincrypt.h>
#include <chrono>
#include <array>
#include <cwctype>
namespace fl
{
namespace
{
struct InvalidCiphertext : std::runtime_error
{
    using std::runtime_error::runtime_error;
};
std::vector<BYTE> Crypt(std::span<const BYTE> b, bool protect)
{
    if (b.empty())
        throw InvalidCiphertext("store.emptyCipher");
    DATA_BLOB input{static_cast<DWORD>(b.size()), const_cast<BYTE *>(b.data())}, output{};
    BOOL ok = protect ? CryptProtectData(&input, L"FaceLogin3", nullptr, nullptr, nullptr,
                                         CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &output)
                      : CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                                           CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!ok && !protect && GetLastError() == ERROR_INVALID_DATA)
        throw InvalidCiphertext("store.crypto");
    Check(ok, "store.crypto");
    std::vector<BYTE> r(output.pbData, output.pbData + output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return r;
}
void Exec(sqlite3 *d, const char *s)
{
    if (sqlite3_exec(d, s, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error("store.sql");
}
struct Query
{
    sqlite3_stmt *s = nullptr;
    explicit Query(sqlite3 *d, const char *q)
    {
        if (sqlite3_prepare_v2(d, q, -1, &s, nullptr) != SQLITE_OK)
            throw std::runtime_error("store.query");
    }
    ~Query()
    {
        sqlite3_finalize(s);
    }
    void text(int n, const std::string &v)
    {
        if (sqlite3_bind_text(s, n, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT) != SQLITE_OK)
            throw std::runtime_error("store.bind");
    }
    void blob(int n, const std::vector<BYTE> &v)
    {
        if (sqlite3_bind_blob(s, n, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT) != SQLITE_OK)
            throw std::runtime_error("store.bind");
    }
    bool row()
    {
        int r = sqlite3_step(s);
        if (r == SQLITE_ROW)
            return true;
        if (r != SQLITE_DONE)
            throw std::runtime_error("store.step");
        return false;
    }
    std::string text(int n)
    {
        auto *p = sqlite3_column_text(s, n);
        return p ? reinterpret_cast<const char *>(p) : "";
    }
    std::vector<BYTE> blob(int n)
    {
        auto *p = static_cast<const BYTE *>(sqlite3_column_blob(s, n));
        int size = sqlite3_column_bytes(s, n);
        return p ? std::vector<BYTE>(p, p + size) : std::vector<BYTE>{};
    }
};
struct Transaction
{
    sqlite3 *d;
    bool done = false;
    explicit Transaction(sqlite3 *db) : d(db)
    {
        Exec(d, "BEGIN IMMEDIATE");
    }
    ~Transaction()
    {
        if (!done)
            sqlite3_exec(d, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void commit()
    {
        Exec(d, "COMMIT");
        done = true;
    }
};
std::vector<BYTE> PasswordBlob(const Secret &p, bool empty)
{
    if (empty != p.view().empty())
        throw std::runtime_error("credential.emptyState");
    return ProtectBytes({reinterpret_cast<const BYTE *>(p.c_str()), (p.view().size() + 1) * sizeof(wchar_t)});
}
} // namespace
std::vector<BYTE> ProtectBytes(std::span<const BYTE> b)
{
    return Crypt(b, true);
}
std::vector<BYTE> UnprotectBytes(std::span<const BYTE> b)
{
    return Crypt(b, false);
}
Store::Store(const std::filesystem::path &p)
{
    if (sqlite3_open_v2(Utf8(p.wstring()).c_str(), &db_,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK)
    {
        if (db_)
            sqlite3_close(db_);
        db_ = nullptr;
        throw std::runtime_error("store.open");
    }
    try
    {
        sqlite3_busy_timeout(db_, 3000);
        Query version(db_, "PRAGMA user_version");
        version.row();
        if (sqlite3_column_int(version.s, 0) > 2)
            throw std::runtime_error("store.futureVersion");
        Exec(
            db_,
            "PRAGMA foreign_keys=ON; PRAGMA journal_mode=DELETE; PRAGMA secure_delete=ON; CREATE TABLE IF "
            "NOT EXISTS accounts(sid TEXT PRIMARY KEY, identity BLOB NOT NULL,password BLOB NOT "
            "NULL,passwordless INTEGER NOT NULL CHECK(passwordless IN(0,1))); CREATE TABLE IF NOT EXISTS "
            "faces(id INTEGER PRIMARY KEY AUTOINCREMENT,sid TEXT NOT NULL REFERENCES accounts(sid) ON DELETE "
            "CASCADE,label TEXT NOT NULL,compat TEXT NOT NULL,embedding BLOB NOT NULL);CREATE TABLE IF NOT "
            "EXISTS settings(id INTEGER PRIMARY KEY CHECK(id=1),json TEXT NOT NULL);");
        if (sqlite3_column_int(version.s, 0) < 2)
        {
            Transaction migration(db_);
            Exec(db_, "ALTER TABLE faces ADD COLUMN created INTEGER NOT NULL DEFAULT 0; PRAGMA user_version=2;");
            migration.commit();
        }
    }
    catch (...)
    {
        sqlite3_close(db_);
        db_ = nullptr;
        throw;
    }
}
Store::~Store()
{
    sqlite3_close(db_);
}
void Store::Enroll(const Identity &i, const Secret &p, bool passwordless, const FaceTemplate &f)
{
    if (!i.verified || i.sid != f.sid || f.label.size() > 256 || f.compatibility.empty())
        throw std::runtime_error("enrollment.invalid");
    auto embedding = Normalize(f.embedding);
    auto encrypted =
        ProtectBytes({reinterpret_cast<BYTE *>(embedding.data()), embedding.size() * sizeof(float)});
    Wipe(embedding);
    Json identity = i;
    auto text = identity.dump();
    auto idBlob = ProtectBytes({reinterpret_cast<const BYTE *>(text.data()), text.size()});
    auto pass = PasswordBlob(p, passwordless);
    Transaction t(db_);
    Query count(db_, "SELECT count(*) FROM faces WHERE sid=?");
    count.text(1, i.sid);
    count.row();
    if (sqlite3_column_int(count.s, 0) >= 10)
        throw std::runtime_error("enrollment.limit");
    Query account(db_,
                  "INSERT INTO accounts VALUES(?,?,?,?) ON CONFLICT(sid) DO UPDATE SET "
                  "identity=excluded.identity,password=excluded.password,passwordless=excluded.passwordless");
    account.text(1, i.sid);
    account.blob(2, idBlob);
    account.blob(3, pass);
    sqlite3_bind_int(account.s, 4, passwordless);
    account.row();
    Query face(db_, "INSERT INTO faces(sid,label,compat,embedding,created)VALUES(?,?,?,?,?)");
    face.text(1, i.sid);
    face.text(2, f.label);
    face.text(3, f.compatibility);
    face.blob(4, encrypted);
    sqlite3_bind_int64(face.s, 5, std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    face.row();
    t.commit();
}
Identity Store::Account(const std::string &sid)
{
    Query q(db_, "SELECT identity FROM accounts WHERE sid=?");
    q.text(1, sid);
    if (!q.row())
        throw std::runtime_error("account.missing");
    auto b = UnprotectBytes(q.blob(0));
    auto i = Json::parse(b.begin(), b.end()).get<Identity>();
    Wipe(b);
    if (i.sid != sid)
        throw std::runtime_error("identity.mismatch");
    return i;
}
Secret Store::Password(const std::string &sid)
{
    Query q(db_, "SELECT password,passwordless FROM accounts WHERE sid=?");
    q.text(1, sid);
    if (!q.row())
        throw std::runtime_error("account.missing");
    auto b = UnprotectBytes(q.blob(0));
    if (b.size() < 2 || b.size() % 2 || b[b.size() - 1] || b[b.size() - 2])
    {
        Wipe(b);
        throw std::runtime_error("store.corrupt");
    }
    Secret result(std::wstring_view(reinterpret_cast<const wchar_t *>(b.data()), b.size() / 2 - 1));
    Wipe(b);
    if (result.view().empty() != (sqlite3_column_int(q.s, 1) != 0))
        throw std::runtime_error("store.emptyState");
    return result;
}
bool FaceRows::CanMatch(const std::string &compatibility, const std::string &owner) const
{
    // Removing a damaged competing candidate can change the cross-account margin.
    return std::none_of(damaged.begin(), damaged.end(), [&](const FaceTemplate &row) {
        return (row.compatibility.empty() || row.compatibility == compatibility) &&
               (owner.empty() || row.sid != owner);
    });
}

FaceRows Store::ReadFaceRows(const std::string *sid)
{
    Query q(db_, sid ? "SELECT id,sid,label,compat,embedding,created FROM faces WHERE sid=?"
                     : "SELECT id,sid,label,compat,embedding,created FROM faces");
    if (sid)
        q.text(1, *sid);
    FaceRows result;
    while (q.row())
    {
        FaceTemplate face;
        face.id = sqlite3_column_int64(q.s, 0);
        face.sid = q.text(1);
        face.label = q.text(2);
        face.compatibility = q.text(3);
        face.createdAt = sqlite3_column_int64(q.s, 5);
        std::vector<BYTE> bytes;
        try
        {
            bytes = UnprotectBytes(q.blob(4));
        }
        catch (const InvalidCiphertext &)
        {
            result.damaged.push_back(std::move(face));
            continue;
        }
        std::array<float, 512> values{};
        const bool sized = bytes.size() == sizeof(values);
        if (sized)
            memcpy(values.data(), bytes.data(), bytes.size());
        Wipe(bytes);
        try
        {
            if (!sized)
                throw std::runtime_error("store.embedding");
            face.embedding = Normalize(values);
        }
        catch (const std::runtime_error &)
        {
            SecureZeroMemory(values.data(), sizeof(values));
            result.damaged.push_back(std::move(face));
            continue;
        }
        SecureZeroMemory(values.data(), sizeof(values));
        result.usable.push_back(std::move(face));
    }
    return result;
}

std::vector<FaceTemplate> Store::Faces()
{
    return ReadFaceRows().usable;
}
void Store::DeleteFace(const std::string &sid, int64_t id)
{
    Transaction t(db_);
    Query q(db_, "DELETE FROM faces WHERE sid=? AND id=?");
    q.text(1, sid);
    sqlite3_bind_int64(q.s, 2, id);
    q.row();
    Query cleanup(
        db_,
        "DELETE FROM accounts WHERE sid=? AND NOT EXISTS(SELECT 1 FROM faces WHERE faces.sid=accounts.sid)");
    cleanup.text(1, sid);
    cleanup.row();
    t.commit();
}
void Store::RenameFace(const std::string &sid, int64_t id, const std::string &label)
{
    auto name = Wide(label);
    if (name.empty() || name.size() > 80 || std::all_of(name.begin(), name.end(), iswspace) ||
        std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 32 || c == 127; }))
        throw std::runtime_error("face.invalidName");
    Transaction transaction(db_);
    Query q(db_, "UPDATE faces SET label=? WHERE sid=? AND id=?");
    q.text(1, label);
    q.text(2, sid);
    sqlite3_bind_int64(q.s, 3, id);
    q.row();
    if (sqlite3_changes(db_) != 1)
        throw std::runtime_error("face.missing");
    transaction.commit();
}
void Store::UpdatePassword(const Identity &i, const Secret &p, bool empty)
{
    auto blob = PasswordBlob(p, empty);
    Query q(db_, "UPDATE accounts SET password=?,passwordless=? WHERE sid=?");
    q.blob(1, blob);
    sqlite3_bind_int(q.s, 2, empty);
    q.text(3, i.sid);
    q.row();
    if (sqlite3_changes(db_) != 1)
        throw std::runtime_error("account.missing");
}
Json Store::Settings()
{
    Json defaults{{"language", "auto"},
                  {"model", "buffalo_l"},
                  {"liveness", "antispoof"},
                  {"antispoofThreshold", DefaultAntiSpoofThreshold},
                  {"livenessThreshold", DefaultLivenessProbability},
                  {"camera", ""},
                  {"rotation", 0},
                  {"coldBootAuto", true},
                  {"resident", false}};
    Query q(db_, "SELECT json FROM settings WHERE id=1");
    if (!q.row())
        return defaults;
    auto value = Json::parse(q.text(0));
    for (auto &[key, fallback] : defaults.items())
        if (!value.contains(key))
            value[key] = fallback;
    return value;
}
void Store::Settings(const Json &j)
{
    if (j.value("model", "") != "buffalo_l" && j.value("model", "") != "antelopev2")
        throw std::runtime_error("settings.model");
    auto live = j.value("liveness", "");
    if (live != "none" && live != "blink" && live != "antispoof")
        throw std::runtime_error("settings.liveness");
    int rotation = j.value("rotation", 0);
    if (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270)
        throw std::runtime_error("settings.rotation");
    auto language = j.value("language", "auto");
    if (language != "auto" && language != "zh-CN" && language != "en-US" && language != "ko-KR")
        throw std::runtime_error("settings.language");
    float antispoofThreshold = j.value("antispoofThreshold", DefaultAntiSpoofThreshold);
    if (!std::isfinite(antispoofThreshold) || antispoofThreshold < MinimumAntiSpoofThreshold ||
        antispoofThreshold > 10.0f)
        throw std::runtime_error("settings.antispoofThreshold");
    float livenessThreshold = j.value("livenessThreshold", DefaultLivenessProbability);
    if (!std::isfinite(livenessThreshold) || livenessThreshold < MinimumLivenessProbability ||
        livenessThreshold > .99f)
        throw std::runtime_error("settings.livenessThreshold");
    if (j.contains("resident") && !j["resident"].is_boolean())
        throw std::runtime_error("settings.resident");
    Json stored = j;
    stored["antispoofThreshold"] = antispoofThreshold;
    stored["livenessThreshold"] = livenessThreshold;
    stored["resident"] = j.value("resident", false);
    Query q(db_, "INSERT INTO settings VALUES(1,?) ON CONFLICT(id)DO UPDATE SET json=excluded.json");
    q.text(1, stored.dump());
    q.row();
}
} // namespace fl
