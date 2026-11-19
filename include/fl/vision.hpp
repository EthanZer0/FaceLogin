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

// The model expects RGB, 0..1, CHW. The input image is OpenCV BGR.
std::vector<float> AntiSpoofTensor(const cv::Mat &bgr);

// A blink is a closed/open transition relative to the face's own open-eye
// baseline. The 106-point model's EAR is around 0.1 for an open eye, so the
// old fixed 0.09/0.13 pair rejected normal open eyes after a blink. A result
// also remains valid for a short window so a verified face cannot be replaced
// by a still image indefinitely.
class BlinkState
{
    static constexpr float ClosedFloor = .06f, OpenFloor = .065f;
    static constexpr float ClosedRatio = .60f, OpenRatio = .78f;
    static constexpr uint64_t ClosedTimeoutMs = 1500, FreshnessMs = 3000;
    bool closed_ = false, expired_ = false;
    float baseline_ = 0;
    uint64_t closedAt_ = 0, opened_ = 0;

  public:
    bool Observe(float ear, uint64_t now)
    {
        if (!std::isfinite(ear) || now < opened_)
            return false;
        if (baseline_ <= 0)
            baseline_ = ear;
        const float closeLimit = std::max(ClosedFloor, baseline_ * ClosedRatio);
        const float openLimit = std::max(OpenFloor, baseline_ * OpenRatio);

        if (closed_ && now - closedAt_ > ClosedTimeoutMs)
        {
            closed_ = false;
            expired_ = true;
        }
        if (expired_)
        {
            // A long closure (or a look-down) must be followed by a fresh
            // open-eye baseline before another blink can count.
            if (ear < closeLimit)
                return false;
            expired_ = false;
        }
        if (ear < closeLimit)
        {
            if (!closed_)
            {
                closed_ = true;
                closedAt_ = now;
            }
            return false;
        }
        if (closed_)
        {
            if (ear > openLimit)
            {
                closed_ = false;
                opened_ = now;
                return true;
            }
            return false;
        }
        baseline_ = std::max(ear, baseline_ * .95f + ear * .05f);
        return opened_ && now - opened_ <= FreshnessMs;
    }
    void Reset()
    {
        closed_ = expired_ = false;
        baseline_ = 0;
        closedAt_ = opened_ = 0;
    }
    bool Seen(uint64_t now) const
    {
        return opened_ && now >= opened_ && now - opened_ <= FreshnessMs;
    }
};

class Pipeline
{
    Ort::Env env_{ORT_LOGGING_LEVEL_ERROR, "FaceLogin3"};
    Ort::SessionOptions options_;
    std::unique_ptr<Ort::Session> detector_, recognizer_, landmark_, liveness_, antispoof_;
    ModelManifest model_;
    std::vector<float> livenessIdentity_;
    BlinkState blink_;
    float livenessThreshold_ = 0, antispoofThreshold_ = 0;
    std::vector<Detection> Detect(const cv::Mat &, AnalysisTimings &);
    std::vector<float> Recognize(const cv::Mat &);
    bool Blink(const cv::Mat &, const Detection &, float *score = nullptr);
    bool Liveness(const cv::Mat &, const Detection &, float *score = nullptr);
    bool AntiSpoof(const cv::Mat &, const Detection &, float *score = nullptr);

  public:
    void ResetAttempt()
    {
        blink_.Reset();
        livenessIdentity_.clear();
    }
    explicit Pipeline(const std::filesystem::path &models, int threads = 2,
                      std::string_view liveness = "all", float antispoofThreshold = 0,
                      float livenessThreshold = 0);
    Json Analyze(const cv::Mat &, const std::string &liveness, bool extractIdentity = true,
                 bool measure = false);
};
} // namespace fl
