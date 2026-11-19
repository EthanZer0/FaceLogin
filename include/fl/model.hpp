#pragma once
#include "base.hpp"
#include <string_view>
namespace fl
{
std::string Sha256(const std::filesystem::path &);
std::filesystem::path ModelDirectory(const std::string &id, const std::filesystem::path &importedRoot,
                                     const std::filesystem::path &bundledRoot);
std::filesystem::path ModelDirectory(const std::string &id);
Json VerifyBundledModels(const std::filesystem::path &root);
struct ModelManifest
{
    std::string id, compatibility, recognizer, detector, landmark, liveness, antispoof;
    float threshold = 0, margin = 0;
    Json document;
    static ModelManifest Load(const std::filesystem::path &directory);
};

ModelManifest LoadModelForSelection(const std::string &id, const std::filesystem::path &directory);

// A mode is available only when the active pack carries its required model.
// "none" is always available and is the fail-safe default for older packs.
// The upstream model default is 0.5, but that operating point accepts printed
// and screen-replay samples in practice. Product default is stricter; the
// per-device setting can tune it while retaining a hard lower bound.
inline constexpr float MinimumAntiSpoofThreshold = .5f;
inline constexpr float DefaultAntiSpoofThreshold = 2.0f;
inline float AntiSpoofThreshold(float configured)
{
    return std::max(MinimumAntiSpoofThreshold, configured);
}

// InsightFace liveness addon: 80x80 aligned RGB, output live probability.
inline constexpr float MinimumLivenessProbability = .05f;
inline constexpr float DefaultLivenessProbability = .8f;
inline float LivenessProbability(float configured)
{
    return std::clamp(configured, MinimumLivenessProbability, .99f);
}

inline bool LivenessAvailable(const ModelManifest &manifest, std::string_view mode)
{
    if (mode == "none")
        return true;
    if (mode == "blink")
        return !manifest.landmark.empty();
    if (mode == "antispoof")
        return (!manifest.liveness.empty() && manifest.document.contains("liveness")) ||
               (!manifest.antispoof.empty() && manifest.document.contains("antispoof"));
    return false;
}

inline std::vector<std::string> AvailableLiveness(const ModelManifest &manifest)
{
    std::vector<std::string> modes{"none"};
    if (!manifest.landmark.empty())
        modes.push_back("blink");
    if ((!manifest.liveness.empty() && manifest.document.contains("liveness")) ||
        (!manifest.antispoof.empty() && manifest.document.contains("antispoof")))
        modes.push_back("antispoof");
    return modes;
}
} // namespace fl
