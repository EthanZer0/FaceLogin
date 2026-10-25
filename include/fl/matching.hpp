#pragma once
#include "base.hpp"
#include <optional>
namespace fl
{
std::vector<float> Normalize(std::span<const float>);
float Cosine(std::span<const float>, std::span<const float>);
struct FaceTemplate
{
    int64_t id = 0;
    std::string sid, label, compatibility;
    std::vector<float> embedding;
    uint64_t createdAt = 0;
};
struct Match
{
    std::string sid;
    float score = 0;
};
std::optional<Match> MatchFace(std::span<const float>, const std::vector<FaceTemplate> &,
                               const std::string &compatibility, float threshold, float margin,
                               const std::string &targetSid = "");
} // namespace fl
