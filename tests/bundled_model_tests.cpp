#include "fl/model.hpp"
#include <gtest/gtest.h>
using namespace fl;
namespace
{
class BundledModels : public testing::Test
{
  protected:
    std::filesystem::path root = std::filesystem::temp_directory_path() /
                                 (L"FaceLogin-model-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                  std::to_wstring(GetTickCount64()));
    void SetUp() override
    {
        std::filesystem::create_directories(root / "imported");
        std::filesystem::create_directories(root / "bundled");
    }
    void TearDown() override
    {
        auto resolved = std::filesystem::weakly_canonical(root);
        ASSERT_EQ(resolved.parent_path(),
                  std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()));
        ASSERT_TRUE(resolved.filename().wstring().starts_with(L"FaceLogin-model-test-"));
        std::filesystem::remove_all(root);
    }
    void Pack(const std::string &id)
    {
        auto directory = root / "bundled" / id;
        std::filesystem::create_directories(directory);
        Json files = Json::object();
        for (auto role : {"detector", "recognizer", "landmark", "liveness"})
        {
            auto name = std::string(role) + ".onnx";
            {
                std::ofstream out(directory / name);
                out << "fixture-" << id << role;
            }
            files[role] = {{"name", name}, {"sha256", Sha256(directory / name)}};
        }
        Json manifest{{"schema", 1},
                      {"id", id},
                      {"source", "fixture:official-archive"},
                      {"license", "fixture only"},
                      {"embeddingDimension", 512},
                      {"preprocessing", "arcface-rgb-127.5-v1"},
                      {"alignment", "arcface-five-point-v1"},
                      {"threshold", .5},
                      {"margin", .08},
                      {"files", files},
                      {"liveness",
                       {{"adapter", "insightface-80-rgb-prob-v1"}, {"threshold", .8}}}};
        std::ofstream(directory / "manifest.json") << manifest.dump();
    }
};
} // namespace
TEST_F(BundledModels, FreshInstallationResolvesBothOfflinePacks)
{
    Pack("buffalo_l");
    Pack("antelopev2");
    for (auto id : {"buffalo_l", "antelopev2"})
        EXPECT_EQ(ModelDirectory(id, root / "imported", root / "bundled"), root / "bundled" / id);
    EXPECT_EQ(VerifyBundledModels(root / "bundled")["models"].size(), 2);
    EXPECT_EQ(VerifyBundledModels(root / "bundled")["default"], "buffalo_l");
}
TEST_F(BundledModels, ImportedModelsRemainAuthoritativeOnUpgrade)
{
    Pack("buffalo_l");
    std::filesystem::create_directories(root / "imported" / "buffalo_l");
    auto selected = ModelDirectory("buffalo_l", root / "imported", root / "bundled");
    EXPECT_EQ(selected, root / "imported" / "buffalo_l");
    EXPECT_THROW(ModelManifest::Load(selected), std::exception);
    EXPECT_NO_THROW(ModelManifest::Load(root / "bundled" / "buffalo_l"));
}
TEST_F(BundledModels, MissingOrCorruptBundleDoesNotPassVerification)
{
    Pack("buffalo_l");
    EXPECT_THROW(VerifyBundledModels(root / "bundled"), std::exception);
    Pack("antelopev2");
    std::ofstream(root / "bundled" / "antelopev2" / "recognizer.onnx", std::ios::app) << "corrupt";
    EXPECT_THROW(VerifyBundledModels(root / "bundled"), std::exception);
}
TEST_F(BundledModels, RejectsUnknownIdsAndMislabeledBundles)
{
    EXPECT_THROW(ModelDirectory("../buffalo_l", root / "imported", root / "bundled"), std::exception);
    Pack("buffalo_l");
    Pack("antelopev2");
    auto manifest = ReadJson(root / "bundled" / "antelopev2" / "manifest.json");
    manifest["id"] = "buffalo_l";
    std::ofstream(root / "bundled" / "antelopev2" / "manifest.json") << manifest.dump();
    EXPECT_THROW(VerifyBundledModels(root / "bundled"), std::exception);
}

TEST_F(BundledModels, SelectionDistinguishesAbsentPacksFromCorruptOrWrongPacks)
{
    const auto selected = root / "bundled" / "antelopev2";
    const auto errorCode = [&](const std::string &id, const std::filesystem::path &path) -> std::string {
        try { LoadModelForSelection(id, path); }
        catch (const std::exception &error) { return error.what(); }
        return {};
    };
    EXPECT_EQ(errorCode("antelopev2", selected), "model.notInstalled");
    std::filesystem::create_directories(selected);
    EXPECT_EQ(errorCode("antelopev2", selected), "model.needsRepair");
    Pack("antelopev2");
    EXPECT_EQ(errorCode("antelopev2", selected), "");
    EXPECT_EQ(errorCode("buffalo_l", selected), "model.needsRepair");
    std::ofstream(selected / "recognizer.onnx", std::ios::app) << "damaged";
    EXPECT_EQ(errorCode("antelopev2", selected), "model.needsRepair");
}
