#pragma once
#include "model.hpp"
#include "camera.hpp"
#include "analysis_timings.hpp"
#include <opencv2/core.hpp>
#include <onnxruntime_cxx_api.h>
#include <memory>
namespace fl
{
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
    std::vector<Detection> Detect(const cv::Mat &, AnalysisTimings &);
    std::vector<float> Recognize(const cv::Mat &);
    bool Blink(const cv::Mat &, const Detection &);
    bool AntiSpoof(const cv::Mat &, const Detection &);

  public:
    explicit Pipeline(const std::filesystem::path &models, int threads = 2);
    Json Analyze(const cv::Mat &, const std::string &liveness, bool extractIdentity = true,
                 bool measure = false);
};
} // namespace fl
