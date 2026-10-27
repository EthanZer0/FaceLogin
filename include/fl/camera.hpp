#pragma once
#include "base.hpp"
#include <opencv2/core.hpp>
#include <memory>
namespace fl
{
struct CameraDevice
{
    std::string id, name;
};
class Camera
{
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    Camera();
    ~Camera();
    static std::vector<CameraDevice> Devices();
    void Open(const std::string &id, bool previewProfile = false);
    uint64_t CapturedAt() const;
    cv::Mat Frame();
};
} // namespace fl
