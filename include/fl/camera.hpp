#pragma once
#include "base.hpp"
#include <opencv2/core.hpp>
#include <memory>
#include <optional>
namespace fl
{
struct CameraDevice
{
    std::string id, name;
};
struct CameraOpenTiming
{
    enum Backend { MediaFoundation, DirectShow };
    Backend backend = MediaFoundation;
    std::optional<double> mfAttempt, mfEnumerate, mfSelect, mfActivate, mfReader, mfFormat, mfCleanup, directShow;
};
class Camera
{
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    Camera();
    ~Camera();
    static std::vector<CameraDevice> Devices();
    void Open(const std::string &id, bool previewProfile = false, CameraOpenTiming *timing = nullptr);
    uint64_t CapturedAt() const;
    cv::Mat Frame();
};
} // namespace fl
