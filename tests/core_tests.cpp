#include <gtest/gtest.h>
#include "fl/auth_failure.hpp"
#include "fl/identity.hpp"
#include "fl/protocol.hpp"
#include "fl/matching.hpp"
#include "fl/storage.hpp"
#include "fl/model.hpp"
#include "fl/status_gate.hpp"
#include <limits>
using namespace fl;
TEST(ProgressStatusGate, DebouncesTransientFaceGuidanceWithoutHidingPersistentState)
{
    ProgressStatusGate gate;
    EXPECT_EQ(gate.Update("vision.recognizing"), "vision.recognizing");
    EXPECT_EQ(gate.Update("vision.multipleFaces"), "vision.recognizing");
    EXPECT_EQ(gate.Update("vision.multipleFaces"), "vision.recognizing");
    EXPECT_EQ(gate.Update("vision.multipleFaces"), "vision.multipleFaces");
    EXPECT_EQ(gate.Update("vision.recognizing"), "vision.recognizing");
    EXPECT_EQ(gate.Update("vision.multipleFaces"), "vision.recognizing");
}
TEST(ProgressStatusGate, RequiresTwoFramesForNoFaceAndNoMatch)
{
    ProgressStatusGate gate;
    EXPECT_EQ(gate.Update("vision.noFace"), "vision.recognizing");
    EXPECT_EQ(gate.Update("vision.noFace"), "vision.noFace");
    EXPECT_EQ(gate.Update("vision.noMatch"), "vision.noFace");
    EXPECT_EQ(gate.Update("vision.noMatch"), "vision.noMatch");
}
TEST(AuthProtocol, TerminalFailureAndReceiptRoundTrip)
{
    Envelope failed;
    failed.type = Message::AttemptFailed;
    failed.request = 11;
    failed.attempt = 12;
    failed.session = 3;
    SetBody(failed, {{"ok", false}, {"kind", "liveness"}, {"code", "liveness.antispoofFailed"}});
    auto decoded = Decode(Encode(failed));
    EXPECT_EQ(decoded.type, Message::AttemptFailed);
    EXPECT_FALSE(Body(decoded).value("ok", true));
    EXPECT_EQ(Body(decoded).value("code", ""), "liveness.antispoofFailed");

    Envelope ack;
    ack.type = Message::AttemptResultAck;
    ack.request = 11;
    ack.attempt = 12;
    ack.session = 3;
    SetBody(ack, Json::object());
    EXPECT_EQ(Decode(Encode(ack)).type, Message::AttemptResultAck);
}
TEST(AuthProtocol, TransportIsNotClassifiedAsRecognitionTimeout)
{
    EXPECT_EQ(auth::FailureKind("liveness.antispoofFailed"), "liveness");
    EXPECT_EQ(auth::FailureKind("vision.timeout"), "timeout");
    EXPECT_EQ(auth::FailureKind("ipc.transfer: 232;worker.exit=1"), "transport");
    EXPECT_EQ(auth::FailureKind("ipc.timeout"), "transport");
    EXPECT_EQ(auth::FailureKind("camera.busy"), "camera");
    EXPECT_EQ(auth::FailureKind("auth.sessionChanged"), "auth");
    EXPECT_EQ(auth::FailureKind("model.compatibility"), "model");
    EXPECT_EQ(auth::FailureKind("unit.failed"), "internal");
}
TEST(Identity, UpnIsNotClassificationEvidence)
{
    EXPECT_EQ(Classify("CORP", "PC"), AccountKind::ActiveDirectory);
    EXPECT_EQ(Classify("CORP", "PC", true), AccountKind::ActiveDirectory);
    EXPECT_EQ(Classify("PC", "PC"), AccountKind::Local);
    EXPECT_EQ(Classify("MicrosoftAccount", "PC"), AccountKind::MicrosoftAccount);
    EXPECT_EQ(Classify("AzureAD", "PC"), AccountKind::Entra);
    EXPECT_EQ(Classify("", "PC"), AccountKind::Unknown);
    EXPECT_EQ(Classify("PC", "PC", true), AccountKind::MicrosoftAccount);
}
TEST(Identity, VerifiedOfflineCacheOnly)
{
    Identity cache;
    cache.sid = "S-1-5-21-123-456-789-98765";
    cache.domain = "CORP";
    cache.username = "alice";
    cache.qualified = "CORP\\alice";
    cache.kind = AccountKind::ActiveDirectory;
    cache.verified = true;
    EXPECT_EQ(ResolveSid(cache.sid, &cache).kind, AccountKind::ActiveDirectory);
    cache.verified = false;
    EXPECT_THROW(ResolveSid(cache.sid, &cache), std::exception);
    cache.verified = true;
    cache.sid = "S-1-5-21-123-456-789-11111";
    EXPECT_THROW(ResolveSid("S-1-5-21-123-456-789-98765", &cache), std::exception);
}
TEST(Protocol, RoundTripUnicodeAndDelimiters)
{
    Envelope e;
    e.type = Message::CommitEnrollment;
    e.request = 7;
    e.attempt = 9;
    e.session = 2;
    SetBody(e, {{"name", "名字:with:colons"}});
    auto r = Decode(Encode(e));
    EXPECT_EQ(r.request, 7);
    EXPECT_EQ(r.attempt, 9);
    EXPECT_EQ(r.session, 2);
    EXPECT_EQ(Body(r), Body(e));
}
TEST(Protocol, RejectsMalformedFrames)
{
    Envelope e;
    SetBody(e, Json::object());
    auto b = Encode(e);
    auto truncated = b;
    truncated.pop_back();
    EXPECT_THROW(Decode(truncated), std::exception);
    b[4] = 2;
    EXPECT_THROW(Decode(b), std::exception);
    b = Encode(e);
    b[6] = 0xff;
    EXPECT_THROW(Decode(b), std::exception);
    b = Encode(e);
    b[11] = 0x7f;
    EXPECT_THROW(Decode(b), std::exception);
    b = Encode(e);
    b.push_back(0);
    EXPECT_THROW(Decode(b), std::exception);
    e.payload.resize(MaxPayload + 1);
    EXPECT_THROW(Encode(e), std::exception);
}
TEST(Attempt, SingleTerminalAndBoundSession)
{
    Attempt a;
    a.Begin(1, 2);
    EXPECT_FALSE(a.Transition(2, 2, AuthState::Capturing));
    EXPECT_FALSE(a.Transition(1, 3, AuthState::Capturing));
    EXPECT_TRUE(a.Transition(1, 2, AuthState::Capturing));
    EXPECT_FALSE(a.Transition(1, 2, AuthState::Completed));
    EXPECT_TRUE(a.Transition(1, 2, AuthState::Cancelled));
    EXPECT_FALSE(a.Transition(1, 2, AuthState::ReadyToSubmit));
    EXPECT_FALSE(a.Transition(1, 2, AuthState::Failed));
    a.Begin(2, 2);
    EXPECT_TRUE(a.Transition(2, 2, AuthState::Capturing));
    EXPECT_TRUE(a.Transition(2, 2, AuthState::Verifying));
    EXPECT_TRUE(a.Transition(2, 2, AuthState::ReadyToSubmit));
    EXPECT_TRUE(a.Transition(2, 2, AuthState::Submitted));
    EXPECT_TRUE(a.Transition(2, 2, AuthState::Completed));
    EXPECT_FALSE(a.Transition(2, 2, AuthState::Completed));
}
TEST(Authorization, ManagementCannotReleasePasswords)
{
    Peer user;
    user.session = 1;
    EXPECT_THROW(Authorize(user, false, Message::BeginAuthentication, 1), std::exception);
    EXPECT_THROW(Authorize(user, true, Message::BeginAuthentication, 1), std::exception);
    EXPECT_THROW(Authorize(user, false, Message::ActivateModel, 1), std::exception);
    EXPECT_NO_THROW(Authorize(user, false, Message::BeginEnrollment, 1));
    EXPECT_THROW(Authorize(user, false, Message::BeginEnrollment, 2), std::exception);
    user.system = true;
    EXPECT_NO_THROW(Authorize(user, true, Message::BeginAuthentication, 1));
}
TEST(Authorization, DiagnosticSnapshotAcceptsOnlyManagementInTheSameSession)
{
    Peer user;
    user.session = 1;
    EXPECT_NO_THROW(Authorize(user, false, Message::DiagnosticsSnapshot, 1));
    EXPECT_THROW(Authorize(user, false, Message::DiagnosticsSnapshot, 2), std::exception);
    user.system = true;
    EXPECT_THROW(Authorize(user, true, Message::DiagnosticsSnapshot, 1), std::exception);
}
std::vector<float> Vector(float first = 1, float second = 0)
{
    std::vector<float> v(512);
    v[0] = first;
    v[1] = second;
    return v;
}
TEST(Matching, RejectsInvalidVectors)
{
    EXPECT_THROW(Normalize(std::vector<float>(512)), std::exception);
    EXPECT_THROW(Normalize(std::vector<float>(128, 1)), std::exception);
    auto v = Vector();
    v[2] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_THROW(Normalize(v), std::exception);
    EXPECT_NEAR(Cosine(Vector(), Vector()), 1, 1e-6);
}
TEST(Matching, ModelIsolationAndCrossAccountAmbiguity)
{
    std::vector<FaceTemplate> f{{1, "A", "front", "r50", Vector()},
                                {2, "A", "glasses", "r50", Vector()},
                                {3, "B", "front", "r100", Vector()}};
    auto m = MatchFace(Vector(), f, "r50", .5f, .1f);
    ASSERT_TRUE(m);
    EXPECT_EQ(m->sid, "A");
    EXPECT_FALSE(MatchFace(Vector(), f, "r50", .5f, .1f, "B"));
    f.push_back({4, "B", "front", "r50", Vector()});
    EXPECT_FALSE(MatchFace(Vector(), f, "r50", .5f, .1f));
}
class Database : public testing::Test
{
  protected:
    std::filesystem::path path;
    Identity identity;
    void SetUp() override
    {
        path = std::filesystem::temp_directory_path() /
               ("facelogin-test-" + std::to_string(GetTickCount64()) + ".sqlite");
        identity = {"S-1-5-21-1-2-3-1001", "PC", "alice", "PC\\alice", "", "", AccountKind::Local, true};
    }
    void TearDown() override
    {
        std::filesystem::remove(path);
    }
};
TEST_F(Database, RoundTripEncryptedTemplatesAndPassword)
{
    Store db(path);
    FaceTemplate f{0, identity.sid, "戴眼镜", "r50", Vector()};
    db.Enroll(identity, Secret(L"假密码:secret"), false, f);
    EXPECT_EQ(db.Faces().size(), 1);
    EXPECT_EQ(db.Account(identity.sid).qualified, "PC\\alice");
    EXPECT_EQ(db.Password(identity.sid).view(), L"假密码:secret");
    db.UpdatePassword(identity, Secret(L"new"), false);
    EXPECT_EQ(db.Password(identity.sid).view(), L"new");
    auto id = db.Faces()[0].id;
    db.DeleteFace("wrong-sid", id);
    EXPECT_EQ(db.Faces().size(), 1);
    db.DeleteFace(identity.sid, id);
    EXPECT_TRUE(db.Faces().empty());
    EXPECT_THROW(db.Account(identity.sid), std::exception);
}
TEST_F(Database, LimitRollsBackAccountUpdate)
{
    Store db(path);
    FaceTemplate f{0, identity.sid, "face", "r50", Vector()};
    for (int k = 0; k < 10; k++)
        db.Enroll(identity, Secret(L"original"), false, f);
    EXPECT_THROW(db.Enroll(identity, Secret(L"changed"), false, f), std::exception);
    EXPECT_EQ(db.Faces().size(), 10);
    EXPECT_EQ(db.Password(identity.sid).view(), L"original");
}
TEST_F(Database, DamagedProfilesRemainVisibleAndDoNotReduceTheCrossAccountMargin)
{
    Store store(path);
    store.Enroll(identity, Secret(L"test"), false, {0, identity.sid, "good", "r50", Vector()});
    store.Enroll(identity, Secret(L"test"), false, {0, identity.sid, "damaged", "r50", Vector()});
    sqlite3 *raw = nullptr;
    ASSERT_EQ(sqlite3_open(Utf8(path.wstring()).c_str(), &raw), SQLITE_OK);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    ASSERT_EQ(sqlite3_exec(db.get(), "UPDATE faces SET embedding=X'' WHERE label='damaged'",
                           nullptr, nullptr, nullptr), SQLITE_OK);
    const auto rows = store.ReadFaceRows();
    ASSERT_EQ(rows.usable.size(), 1u);
    ASSERT_EQ(rows.damaged.size(), 1u);
    EXPECT_EQ(rows.damaged.front().label, "damaged");
    EXPECT_TRUE(rows.damaged.front().embedding.empty());
    EXPECT_TRUE(rows.CanMatch("r50", identity.sid));
    EXPECT_FALSE(rows.CanMatch("r50", "another-owner"));
    EXPECT_FALSE(rows.CanMatch("r50", ""));
    EXPECT_TRUE(rows.CanMatch("different-model", ""));
    store.DeleteFace(identity.sid, rows.damaged.front().id);
    EXPECT_TRUE(store.ReadFaceRows().damaged.empty());
}
TEST_F(Database, EmptyPasswordMustBeExplicit)
{
    Store db(path);
    FaceTemplate f{0, identity.sid, "face", "r50", Vector()};
    EXPECT_THROW(db.Enroll(identity, Secret{}, false, f), std::exception);
    db.Enroll(identity, Secret{}, true, f);
    EXPECT_TRUE(db.Password(identity.sid).view().empty());
    EXPECT_THROW(UnprotectBytes({}), std::exception);
    EXPECT_THROW(UnprotectBytes(std::vector<BYTE>{0}), std::exception);
}
TEST_F(Database, CorruptionNeverBecomesEmptyPassword)
{
    {
        Store db(path);
        db.Enroll(identity, Secret(L"secret"), false, {0, identity.sid, "face", "r50", Vector()});
    }
    sqlite3 *raw = nullptr;
    ASSERT_EQ(sqlite3_open(Utf8(path.wstring()).c_str(), &raw), SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(raw, "UPDATE accounts SET password=x'00'", nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    Store db(path);
    EXPECT_THROW(db.Password(identity.sid), std::exception);
}
TEST_F(Database, SettingsValidation)
{
    Store db(path);
    auto j = db.Settings();
    EXPECT_EQ(j["liveness"], "antispoof");
    j["rotation"] = 45;
    EXPECT_THROW(db.Settings(j), std::exception);
    j["rotation"] = 90;
    db.Settings(j);
    EXPECT_EQ(db.Settings()["rotation"], 90);
    j["liveness"] = "unknown";
    EXPECT_THROW(db.Settings(j), std::exception);
    j["liveness"] = "blink";
    db.Settings(j);
    EXPECT_EQ(db.Settings()["liveness"], "blink");
    EXPECT_FLOAT_EQ(db.Settings()["antispoofThreshold"], 2.0f);
    j["antispoofThreshold"] = 0.2f;
    EXPECT_THROW(db.Settings(j), std::exception);
    j["antispoofThreshold"] = 2.5f;
    db.Settings(j);
    EXPECT_FLOAT_EQ(db.Settings()["antispoofThreshold"], 2.5f);
    EXPECT_FALSE(j["resident"]);
    j["resident"] = true;
    db.Settings(j);
    EXPECT_TRUE(db.Settings()["resident"]);
    j["resident"] = "true";
    EXPECT_THROW(db.Settings(j), std::exception);
}
TEST_F(Database, RejectsFutureSchemaWithoutDowngrading)
{
    sqlite3 *raw = nullptr;
    ASSERT_EQ(sqlite3_open(Utf8(path.wstring()).c_str(), &raw), SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(raw, "PRAGMA user_version=99", nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    EXPECT_THROW(Store{path}, std::exception);
    ASSERT_EQ(sqlite3_open(Utf8(path.wstring()).c_str(), &raw), SQLITE_OK);
    sqlite3_stmt *statement = nullptr;
    sqlite3_prepare_v2(raw, "PRAGMA user_version", -1, &statement, nullptr);
    ASSERT_EQ(sqlite3_step(statement), SQLITE_ROW);
    EXPECT_EQ(sqlite3_column_int(statement, 0), 99);
    sqlite3_finalize(statement);
    sqlite3_close(raw);
}

TEST(PreviewBoundary, RemovesSecretsAndRejectsInvalidGeometry)
{
    Json privateFrame{{"embedding", {1,2,3}}, {"password", "never-forward"},
                      {"sid", "private"}, {"compatibility", "private-model"}, {"live", true},
                      {"width", 1280}, {"height", 720}, {"status", "vision.ready"},
                      {"boxes", {{1,2,30,40},{"bad",1,2,3}}},
                      {"preview", Json::binary(std::vector<BYTE>{1,2,3})}};
    auto display = PreviewPresentation(privateFrame);
    EXPECT_FALSE(display.contains("embedding")); EXPECT_FALSE(display.contains("password"));
    EXPECT_FALSE(display.contains("sid")); EXPECT_FALSE(display.contains("compatibility"));
    EXPECT_EQ(display["boxes"].size(), 1);
    EXPECT_FALSE(display.contains("preview"));
    EXPECT_EQ(display["previewUrl"],"data:image/jpeg;base64,AQID");
    privateFrame["width"] = -1;
    EXPECT_THROW(PreviewPresentation(privateFrame), std::exception);
    privateFrame["width"] = 1280;
    privateFrame["preview"] = Json::binary(std::vector<BYTE>(150001));
    EXPECT_THROW(PreviewPresentation(privateFrame), std::exception);
}
TEST_F(Database, RenameIsSidScopedAndPreservesCredentials)
{
    Store db(path);
    db.Enroll(identity, Secret(L"dummy"), false, {0,identity.sid,"old","r50",Vector()});
    auto face = db.Faces().front();
    EXPECT_GT(face.createdAt, 0);
    EXPECT_THROW(db.RenameFace("other-sid", face.id, "steal"), std::exception);
    EXPECT_THROW(db.RenameFace(identity.sid, face.id, "   "), std::exception);
    EXPECT_THROW(db.RenameFace(identity.sid, face.id, "bad\nname"), std::exception);
    db.RenameFace(identity.sid, face.id, "眼镜 · 안경");
    EXPECT_EQ(db.Faces().front().label, "眼镜 · 안경");
    EXPECT_EQ(db.Password(identity.sid).view(), L"dummy");
    EXPECT_EQ(db.Faces().front().createdAt, face.createdAt);
}
TEST_F(Database, MigratesVersionOneWithoutInventingHistoricalDates)
{
    sqlite3 *raw = nullptr;
    ASSERT_EQ(sqlite3_open(Utf8(path.wstring()).c_str(), &raw), SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(raw, "CREATE TABLE faces(id INTEGER PRIMARY KEY,sid TEXT,label TEXT,compat TEXT,embedding BLOB); PRAGMA user_version=1", nullptr,nullptr,nullptr), SQLITE_OK);
    sqlite3_close(raw);
    { Store db(path); EXPECT_TRUE(db.Faces().empty()); }
    ASSERT_EQ(sqlite3_open(Utf8(path.wstring()).c_str(), &raw), SQLITE_OK);
    sqlite3_stmt *query = nullptr;
    ASSERT_EQ(sqlite3_prepare_v2(raw, "SELECT dflt_value FROM pragma_table_info('faces') WHERE name='created'", -1,&query,nullptr), SQLITE_OK);
    ASSERT_EQ(sqlite3_step(query),SQLITE_ROW);
    EXPECT_STREQ(reinterpret_cast<const char *>(sqlite3_column_text(query,0)),"0");
    sqlite3_finalize(query); sqlite3_close(raw);
}
