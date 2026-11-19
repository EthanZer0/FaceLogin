#include <gtest/gtest.h>
#include "fl/storage.hpp"
#include "../src/deploy/setup.hpp"

namespace
{
namespace fs = std::filesystem;

class InstallationData : public testing::Test
{
  protected:
    fs::path root = fs::temp_directory_path() /
        (L"FaceLogin-install-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()));
    fs::path oldRoot = root / L"old installation";
    fs::path newRoot = root / L"new installation";
    fs::path oldPrivate = oldRoot / L"data" / L"private";
    fs::path newPrivate = newRoot / L"data" / L"private";

    void SetUp() override
    {
        for (const auto &path : {oldPrivate, newPrivate})
        {
            fs::create_directories(path / L"logs");
            fs::create_directories(path / L"backups");
            fs::create_directories(path.parent_path() / L"models");
        }
    }
    void TearDown() override
    {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

TEST_F(InstallationData, MigratesEncryptedRowsSettingsLogsAndRecoveryMetadata)
{
    const fl::Identity account{"S-1-5-21-1-2-3-1001", "PC", "test", "PC\\test", "", "",
                               fl::AccountKind::Local, true};
    {
        fl::Store db(oldPrivate / L"accounts.sqlite");
        auto settings = db.Settings();
        settings["rotation"] = 90;
        settings["language"] = "ko-KR";
        db.Settings(settings);
        std::vector<float> embedding(512);
        embedding[0] = 1;
        db.Enroll(account, fl::Secret(L"synthetic account"), false,
                  {0, account.sid, "test profile", "unchanged-compatibility", std::move(embedding)});
    }
    std::ofstream(oldPrivate / L"logs" / L"broker.jsonl") << "{\"event\":\"service.started\"}\n";
    std::ofstream(oldPrivate / L"backups" / L"legacy-state.json") << "{\"serviceRunning\":false}";
    fl::setup::Migrate(newRoot, oldRoot, {});
    fl::Store migrated(newPrivate / L"accounts.sqlite");
    EXPECT_EQ(migrated.Settings().at("rotation"), 90);
    EXPECT_EQ(migrated.Settings().at("language"), "ko-KR");
    EXPECT_EQ(migrated.Password(account.sid).view(), L"synthetic account");
    const auto faces = migrated.Faces();
    ASSERT_EQ(faces.size(), 1u);
    EXPECT_EQ(faces.front().compatibility, "unchanged-compatibility");
    EXPECT_TRUE(fs::exists(newPrivate / L"logs" / L"broker.jsonl"));
    EXPECT_TRUE(fs::exists(newPrivate / L"backups" / L"legacy-state.json"));
    EXPECT_TRUE(fs::exists(oldPrivate / L"accounts.sqlite"));
}

TEST_F(InstallationData, UsesSelectedModelWithoutProbingAnOptionalModel)
{
    {
        fl::Store db(oldPrivate / L"accounts.sqlite");
        auto settings = db.Settings();
        settings["model"] = "antelopev2";
        db.Settings(settings);
    }
    const auto check = fl::setup::CheckModel(newRoot, oldRoot);
    EXPECT_EQ(check.id, "antelopev2");
    EXPECT_FALSE(check.ready);
    EXPECT_FALSE(fs::exists(newPrivate / L"accounts.sqlite"));
}

TEST_F(InstallationData, DeclinesToMergeTwoExistingAccountStores)
{
    { fl::Store oldStore(oldPrivate / L"accounts.sqlite"); }
    { fl::Store newStore(newPrivate / L"accounts.sqlite"); }
    EXPECT_THROW(fl::setup::Migrate(newRoot, oldRoot, {}), std::exception);
}

TEST(InstallationDirectory, RejectsUnqualifiedAndNetworkPaths)
{
    EXPECT_THROW(fl::installation::CheckDirectory(L"relative\\FaceLogin3", true), std::exception);
    EXPECT_THROW(fl::installation::CheckDirectory(L"\\\\server\\share\\FaceLogin3", true), std::exception);
    EXPECT_THROW(fl::installation::CheckDirectory(L"C:\\", true), std::exception);
}

TEST(InstallationDirectory, ReportsTheFirstRejectedPath)
{
    try
    {
        fl::installation::CheckDirectory(L"relative\\FaceLogin3", true);
        FAIL() << "Expected an invalid path";
    }
    catch (const fl::installation::PathError &error)
    {
        EXPECT_EQ(error.issue, fl::installation::PathIssue::Invalid);
        EXPECT_EQ(error.path, std::filesystem::path(L"relative\\FaceLogin3"));
    }
}

TEST(InstallationRepair, RequiresOldRegistrationsAndAnUnoccupiedOriginalLocation)
{
    namespace install = fl::installation;
    const auto old = std::filesystem::path(L"D:\\FaceLogin Old");
    const auto moved = std::filesystem::path(L"D:\\FaceLogin Moved");
    const auto broker = install::BrokerCommand(old);
    const auto provider = old / L"FaceLoginCredentialProvider.dll";
    EXPECT_TRUE(install::CanRepairMove(old, moved, false, broker, true, provider));
    EXPECT_TRUE(install::CanRepairMove(old, moved, false, broker, false, {}));
    EXPECT_FALSE(install::CanRepairMove(old, moved, true, broker, true, provider));
    EXPECT_FALSE(install::CanRepairMove(old, moved, false, install::BrokerCommand(moved), true, provider));
    EXPECT_FALSE(install::CanRepairMove(old, moved, false, broker, true, {}));
    EXPECT_FALSE(install::CanRepairMove(old, moved, false, broker, false, provider));
    EXPECT_FALSE(install::CanRepairMove(old, L"d:\\facelogin old", false, broker, true, provider));
}
} // namespace
