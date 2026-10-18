#pragma once
#include "model.hpp"
#include <opencv2/core.hpp>
#include <onnxruntime_cxx_api.h>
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
    void Open(const std::string &id);
    cv::Mat Frame();
};
struct Detection
{
    cv::Rect2f box;
    std::array<cv::Point2f, 5> points;
    float score = 0;
};
cv::Mat Align(const cv::Mat &, const std::array<cv::Point2f, 5> &);
class Pipeline
{
    Ort::Env env_{ORT_LOGGING_LEVEL_ERROR, "FaceLogin3"};
    Ort::SessionOptions options_;
    std::unique_ptr<Ort::Session> detector_, recognizer_, landmark_, antispoof_;
    ModelManifest model_;
    std::vector<float> livenessIdentity_;
    bool eyesClosed_ = false, blinkSeen_ = false;
    std::vector<Detection> Detect(const cv::Mat &);
    std::vector<float> Recognize(const cv::Mat &);
    bool Blink(const cv::Mat &, const Detection &);
    bool AntiSpoof(const cv::Mat &, const Detection &);

  public:
    explicit Pipeline(const std::filesystem::path &models);
    Json Analyze(const cv::Mat &, const std::string &liveness);
};
} // namespace fl
