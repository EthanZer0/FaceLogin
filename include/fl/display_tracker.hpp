#pragma once
#include "base.hpp"
#include <opencv2/core.hpp>
#include <deque>
#include <mutex>
namespace fl::preview
{
// Display-only grayscale history; contains no templates, identities or credential data.
struct DisplayFrame
{
    uint64_t id = 0, captured = 0;
    int width = 0, height = 0;
    cv::Mat gray;
};
class DisplayHistory
{
    std::mutex mutex_;
    std::deque<DisplayFrame> frames_;

  public:
    void Add(uint64_t id, uint64_t captured, const cv::Mat &image);
    std::vector<DisplayFrame> Snapshot();
};
struct DisplayDetection
{
    uint64_t id = 0, captured = 0;
    Json geometry = Json::object();
};
class DisplayTracker
{
    uint64_t detection_ = 0, sourceTime_ = 0;
    bool ready_ = false, active_ = false;
    DisplayFrame last_;
    cv::Rect2f box_;
    std::vector<cv::Point2f> features_, landmarks_, corners_;
    bool Seed(const DisplayFrame &, const Json &);
    bool Advance(const DisplayFrame &);

  public:
    Json Update(const std::vector<DisplayFrame> &, uint64_t displayId, const DisplayDetection *);
};
} // namespace fl::preview
