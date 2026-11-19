#pragma once
#include "fl/installation.hpp"

namespace fl::setup
{
struct ModelCheck
{
    std::string id;
    std::filesystem::path directory;
    bool ready;
};
ModelCheck CheckModel(const std::filesystem::path &target, const std::filesystem::path &previous);
void CopyModel(const std::filesystem::path &source, const std::filesystem::path &target, const std::string &id);
void Migrate(const std::filesystem::path &target, const std::filesystem::path &previous,
             const std::filesystem::path &preparedModel);
void CopyPayload(const std::filesystem::path &source, const std::filesystem::path &target,
                 bool withBundledModels = true);
} // namespace fl::setup
