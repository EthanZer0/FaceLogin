#pragma once
#include "base.hpp"
namespace fl
{
std::string Sha256(const std::filesystem::path &);
std::filesystem::path ModelDirectory(const std::string &id, const std::filesystem::path &importedRoot,
                                     const std::filesystem::path &bundledRoot);
std::filesystem::path ModelDirectory(const std::string &id);
Json VerifyBundledModels(const std::filesystem::path &root);
struct ModelManifest
{
    std::string id, compatibility, recognizer, detector, landmark, antispoof;
    float threshold = 0, margin = 0;
    Json document;
    static ModelManifest Load(const std::filesystem::path &directory);
};
} // namespace fl
