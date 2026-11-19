#include "setup.hpp"
#include "fl/model.hpp"
#include <sqlite3.h>
#include <memory>

namespace fl::setup
{
namespace
{
namespace fs = std::filesystem;

bool Exists(const fs::path &path)
{
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
            return false;
        Check(false, "deploy.source");
    }
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
        throw std::runtime_error("deploy.untrustedInstallDirectory");
    return true;
}

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

Database OpenDatabase(const fs::path &path, int flags)
{
    sqlite3 *raw = nullptr;
    const auto result = sqlite3_open_v2(Utf8(path.wstring()).c_str(), &raw, flags, nullptr);
    Database database(raw, sqlite3_close);
    if (result != SQLITE_OK)
        throw std::runtime_error("deploy.databaseOpen");
    sqlite3_busy_timeout(raw, 3000);
    return database;
}

Statement Query(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *raw = nullptr;
    const auto result = sqlite3_prepare_v2(db, sql, -1, &raw, nullptr);
    Statement statement(raw, sqlite3_finalize);
    if (result != SQLITE_OK)
        throw std::runtime_error("deploy.databaseQuery");
    return statement;
}

std::string StoredModel(const fs::path &privateDir)
{
    const auto path = privateDir / L"accounts.sqlite";
    if (privateDir.empty() || !Exists(path))
        return "buffalo_l";
    auto db = OpenDatabase(path, SQLITE_OPEN_READONLY);
    auto query = Query(db.get(), "SELECT json FROM settings WHERE id=1");
    const auto result = sqlite3_step(query.get());
    if (result == SQLITE_DONE)
        return "buffalo_l";
    if (result != SQLITE_ROW)
        throw std::runtime_error("deploy.databaseQuery");
    const auto *value = sqlite3_column_text(query.get(), 0);
    if (!value)
        throw std::runtime_error("deploy.databaseQuery");
    auto id = Json::parse(reinterpret_cast<const char *>(value)).value("model", std::string("buffalo_l"));
    if (id != "buffalo_l" && id != "antelopev2")
        throw std::runtime_error("model.unsupported");
    return id;
}

void CopyDatabase(const fs::path &source, const fs::path &destination)
{
    auto inside = OpenDatabase(source, SQLITE_OPEN_READONLY);
    auto outside = OpenDatabase(destination, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    auto *backup = sqlite3_backup_init(outside.get(), "main", inside.get(), "main");
    if (!backup)
        throw std::runtime_error("deploy.databaseBackup");
    const auto copied = sqlite3_backup_step(backup, -1);
    const auto complete = sqlite3_backup_finish(backup);
    if (copied != SQLITE_DONE || complete != SQLITE_OK)
        throw std::runtime_error("deploy.databaseBackup");
    auto check = Query(outside.get(), "PRAGMA quick_check");
    if (sqlite3_step(check.get()) != SQLITE_ROW)
        throw std::runtime_error("deploy.databaseIntegrity");
    const auto *result = sqlite3_column_text(check.get(), 0);
    if (!result || std::string_view(reinterpret_cast<const char *>(result)) != "ok")
        throw std::runtime_error("deploy.databaseIntegrity");
}

fs::path DataSource(const fs::path &target, const fs::path &previous)
{
    if (Exists(target / L"data" / L"private" / L"accounts.sqlite"))
        return target / L"data" / L"private";
    if (previous.empty())
        return {};
    const auto consolidated = previous / L"data" / L"private";
    if (Exists(consolidated / L"accounts.sqlite"))
        return consolidated;
    const auto legacy = installation::LegacyRoot();
    return Exists(legacy / L"accounts.sqlite") ? legacy : fs::path{};
}

fs::path ModelSource(const fs::path &target, const fs::path &previous, const fs::path &privateDir,
                     const std::string &id)
{
    const auto current = target / L"data" / L"models" / id;
    if (Exists(current))
        return current;
    if (!privateDir.empty())
    {
        const auto imported = (privateDir.filename() == L"private" ? privateDir.parent_path() : privateDir) /
                              L"models" / id;
        if (Exists(imported))
            return imported;
    }
    if (!previous.empty() && Exists(previous / L"bundled-models" / id))
        return previous / L"bundled-models" / id;
    return target / L"bundled-models" / id;
}

void CopyOptional(const fs::path &source, const fs::path &target)
{
    if (Exists(source) && !Exists(target))
        fs::copy_file(source, target);
}

void CopyTree(const fs::path &source, const fs::path &target)
{
    if (!Exists(source))
        return;
    if (!fs::is_directory(source))
        throw std::runtime_error("deploy.source");
    fs::create_directories(target);
    for (const auto &entry : fs::directory_iterator(source))
    {
        const auto next = target / entry.path().filename();
        if (!Exists(entry.path()))
            throw std::runtime_error("deploy.source");
        if (entry.is_directory())
            CopyTree(entry.path(), next);
        else if (entry.is_regular_file())
            fs::copy_file(entry.path(), next, fs::copy_options::overwrite_existing);
    }
}
} // namespace

ModelCheck CheckModel(const fs::path &target, const fs::path &previous)
{
    const auto privateDir = DataSource(target, previous);
    auto id = StoredModel(privateDir);
    auto source = ModelSource(target, previous, privateDir, id);
    bool ready = false;
    try
    {
        const auto manifest = ModelManifest::Load(source);
        ready = manifest.id == id;
        if (ready && !privateDir.empty())
        {
            auto db = OpenDatabase(privateDir / L"accounts.sqlite", SQLITE_OPEN_READONLY);
            auto query = Query(db.get(), "SELECT json FROM settings WHERE id=1");
            if (sqlite3_step(query.get()) == SQLITE_ROW)
            {
                const auto *value = sqlite3_column_text(query.get(), 0);
                if (!value)
                    throw std::runtime_error("deploy.databaseQuery");
                const auto mode = Json::parse(reinterpret_cast<const char *>(value)).value("liveness", "none");
                ready = LivenessAvailable(manifest, mode);
            }
        }
    }
    catch (const std::exception &)
    {
        ready = false;
    }
    return {std::move(id), std::move(source), ready};
}

void CopyModel(const fs::path &source, const fs::path &target, const std::string &id)
{
    if (source == target)
        return;
    if (!Exists(source) || !Exists(source / L"manifest.json"))
        throw std::runtime_error("model.missing");
    const auto manifest = ModelManifest::Load(source);
    if (manifest.id != id)
        throw std::runtime_error("model.unsupported");
    const auto staging = target.parent_path() / (id + ".setup-stage");
    const auto saved = target.parent_path() / (id + ".setup-previous");
    if (Exists(staging) || Exists(saved))
        throw std::runtime_error("deploy.stagingExists");
    installation::CreateProtectedDirectory(staging, true);
    try
    {
        for (const auto &[role, item] : manifest.document.at("files").items())
        {
            const auto name = Wide(item.at("name").get<std::string>());
            if (!Exists(source / name))
                throw std::runtime_error("model.missing");
            fs::copy_file(source / name, staging / name);
        }
        fs::copy_file(source / L"manifest.json", staging / L"manifest.json");
        ModelManifest::Load(staging);
        if (Exists(target))
            fs::rename(target, saved);
        try
        {
            fs::rename(staging, target);
        }
        catch (...)
        {
            if (Exists(saved))
                fs::rename(saved, target);
            throw;
        }
    }
    catch (...)
    {
        std::error_code error;
        fs::remove_all(staging, error);
        throw;
    }
}

void Migrate(const fs::path &target, const fs::path &previous, const fs::path &preparedModel)
{
    const auto destination = target / L"data" / L"private";
    const auto source = DataSource(target, previous);
    if (!previous.empty() && target != previous && source == destination &&
        (Exists(previous / L"data" / L"private" / L"accounts.sqlite") ||
         Exists(installation::LegacyRoot() / L"accounts.sqlite")))
        throw std::runtime_error("deploy.dataConflict");
    const auto selected = CheckModel(target, previous);
    if (!preparedModel.empty())
        CopyModel(preparedModel, target / L"data" / L"models" / selected.id, selected.id);
    for (const auto *id : {"buffalo_l", "antelopev2"})
    {
        const auto modelTarget = target / L"data" / L"models" / id;
        if (Exists(modelTarget))
            continue;
        const auto modelSource = ModelSource(target, previous, source, id);
        if (Exists(modelSource))
        {
            try
            {
                if (ModelManifest::Load(modelSource).id != id)
                    continue;
            }
            catch (const std::exception &)
            {
                continue;
            }
            CopyModel(modelSource, modelTarget, id);
        }
    }
    if (source.empty() || source == destination)
        return;
    const auto stage = destination / L"accounts.sqlite.setup";
    if (Exists(stage))
        fs::remove(stage);
    CopyDatabase(source / L"accounts.sqlite", stage);
    for (const auto *name : {L"broker.jsonl", L"broker.jsonl.1"})
        CopyOptional(source / L"logs" / name, destination / L"logs" / name);
    const auto legacyBackup = source == installation::LegacyRoot() ? source : source / L"backups";
    for (const auto *name : {L"legacy-registration.hiv", L"legacy-state.json"})
        CopyOptional(legacyBackup / name, destination / L"backups" / name);
    fs::rename(stage, destination / L"accounts.sqlite");
}

void CopyPayload(const fs::path &source, const fs::path &target, bool withBundledModels)
{
    fs::create_directories(target);
    for (const auto &entry : fs::directory_iterator(source))
    {
        const auto name = entry.path().filename();
        const auto text = name.wstring();
        const auto extension = name.extension().wstring();
        const auto next = target / name;
        if (text == L"web" || text == L"locales" || text == L"notices" ||
            (withBundledModels && text == L"bundled-models"))
            CopyTree(entry.path(), next);
        else if (((extension == L".exe" && text.starts_with(L"FaceLogin")) || extension == L".dll" ||
                  text == L"LICENSE" || text == L"THIRD_PARTY.md" || text == L"MODEL_TERMS.txt") &&
                 Exists(entry.path()) && entry.is_regular_file())
            fs::copy_file(entry.path(), next, fs::copy_options::overwrite_existing);
    }
}
} // namespace fl::setup
