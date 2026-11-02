#include "fl/display_tracker.hpp"
#include <opencv2/imgproc.hpp>
#include <opencv2/video/tracking.hpp>
#include <cmath>
namespace fl::preview
{
void DisplayHistory::Add(uint64_t id, uint64_t captured, const cv::Mat &image)
{
    if (image.empty())
        return;
    double scale = std::min(1.0, 320.0 / std::max(image.cols, image.rows));
    cv::Mat small, gray;
    cv::resize(image, small, {}, scale, scale, cv::INTER_AREA);
    cv::cvtColor(small, gray, cv::COLOR_BGR2GRAY);
    std::lock_guard lock(mutex_);
    if (!frames_.empty() && id <= frames_.back().id)
        return;
    frames_.push_back({id, captured, image.cols, image.rows, std::move(gray)});
    while (frames_.size() > 48 || (frames_.size() > 1 && captured >= frames_.front().captured &&
                                   captured - frames_.front().captured > 1500))
        frames_.pop_front();
}
std::vector<DisplayFrame> DisplayHistory::Snapshot()
{
    std::lock_guard lock(mutex_);
    return {frames_.begin(), frames_.end()};
}
bool DisplayTracker::Seed(const DisplayFrame &frame, const Json &geometry)
{
    features_.clear();
    landmarks_.clear();
    if (geometry.value("width", 0) != frame.width || geometry.value("height", 0) != frame.height ||
        !geometry.contains("boxes") || geometry["boxes"].size() != 1 || !geometry.contains("landmarks") ||
        geometry["landmarks"].size() != 5)
        return false;
    const auto &b = geometry["boxes"][0];
    float sx = float(frame.gray.cols) / frame.width, sy = float(frame.gray.rows) / frame.height;
    box_ = cv::Rect2f(b[0].get<float>() * sx, b[1].get<float>() * sy, b[2].get<float>() * sx,
                      b[3].get<float>() * sy);
    corners_ = {box_.tl(), {box_.x + box_.width, box_.y}, {box_.x, box_.y + box_.height}, box_.br()};
    auto roi = cv::Rect(int(box_.x), int(box_.y), int(box_.width), int(box_.height)) &
               cv::Rect(0, 0, frame.gray.cols, frame.gray.rows);
    if (roi.width < 20 || roi.height < 20)
        return false;
    cv::Mat mask = cv::Mat::zeros(frame.gray.size(), CV_8U);
    mask(roi).setTo(255);
    cv::goodFeaturesToTrack(frame.gray, features_, 48, .015, 3, mask, 5);
    if (features_.size() < 8)
        return false;
    for (const auto &p : geometry["landmarks"])
        landmarks_.emplace_back(p[0].get<float>() * sx, p[1].get<float>() * sy);
    last_ = frame;
    return true;
}
namespace
{
cv::Point2f Transform(const cv::Mat &fit, cv::Point2f p)
{
    double a = fit.at<double>(0), b = fit.at<double>(1);
    return {float(a * p.x - b * p.y + fit.at<double>(2)), float(b * p.x + a * p.y + fit.at<double>(3))};
}
cv::Mat Fit(const std::vector<cv::Point2f> &from, const std::vector<cv::Point2f> &to)
{
    cv::Mat a(int(from.size()) * 2, 4, CV_64F), b(int(from.size()) * 2, 1, CV_64F), fit;
    for (int i = 0; i < int(from.size()); ++i)
    {
        a.at<double>(2 * i, 0) = from[i].x;
        a.at<double>(2 * i, 1) = -from[i].y;
        a.at<double>(2 * i, 2) = 1;
        a.at<double>(2 * i, 3) = 0;
        b.at<double>(2 * i) = to[i].x;
        a.at<double>(2 * i + 1, 0) = from[i].y;
        a.at<double>(2 * i + 1, 1) = from[i].x;
        a.at<double>(2 * i + 1, 2) = 0;
        a.at<double>(2 * i + 1, 3) = 1;
        b.at<double>(2 * i + 1) = to[i].y;
    }
    if (!cv::solve(a, b, fit, cv::DECOMP_SVD))
        return {};
    return fit;
}
} // namespace
bool DisplayTracker::Advance(const DisplayFrame &frame)
{
    if (frame.width != last_.width || frame.height != last_.height ||
        frame.gray.size() != last_.gray.size() || frame.captured < last_.captured ||
        frame.captured - last_.captured > 200)
        return false;
    std::vector<cv::Point2f> next, back;
    std::vector<uchar> valid, reverse;
    std::vector<float> errors, reverseErrors;
    cv::calcOpticalFlowPyrLK(last_.gray, frame.gray, features_, next, valid, errors, {15, 15}, 2);
    for (size_t i = 0; i < next.size(); ++i)
        if (!std::isfinite(next[i].x) || !std::isfinite(next[i].y) || next[i].x < 0 || next[i].y < 0 ||
            next[i].x >= frame.gray.cols || next[i].y >= frame.gray.rows)
        {
            valid[i] = 0;
            next[i] = features_[i];
        }
    cv::calcOpticalFlowPyrLK(frame.gray, last_.gray, next, back, reverse, reverseErrors, {15, 15}, 2);
    std::vector<cv::Point2f> from, to;
    for (size_t i = 0; i < features_.size(); ++i)
        if (valid[i] && reverse[i] && errors[i] < 20 && cv::norm(back[i] - features_[i]) < 1.5)
        {
            from.push_back(features_[i]);
            to.push_back(next[i]);
        }
    if (from.size() < 8 || from.size() * 5 < features_.size() * 3)
        return false;
    auto fit = Fit(from, to);
    if (fit.empty())
        return false;
    std::vector<cv::Point2f> inFrom, inTo;
    for (size_t i = 0; i < from.size(); ++i)
        if (cv::norm(Transform(fit, from[i]) - to[i]) < 1.5)
        {
            inFrom.push_back(from[i]);
            inTo.push_back(to[i]);
        }
    if (inFrom.size() < 8 || inFrom.size() * 5 < features_.size() * 3)
        return false;
    fit = Fit(inFrom, inTo);
    if (fit.empty())
        return false;
    double scale = std::hypot(fit.at<double>(0), fit.at<double>(1));
    double angle = std::abs(std::atan2(fit.at<double>(1), fit.at<double>(0)));
    auto center = box_.tl() + cv::Point2f(box_.width / 2, box_.height / 2);
    if (!std::isfinite(scale) || scale < .85 || scale > 1.18 || angle > .22 ||
        cv::norm(Transform(fit, center) - center) > std::min(box_.width, box_.height) * .5)
        return false;
    float left = 1e9f, top = 1e9f, right = -1e9f, bottom = -1e9f;
    for (auto &p : corners_)
    {
        p = Transform(fit, p);
        left = std::min(left, p.x);
        top = std::min(top, p.y);
        right = std::max(right, p.x);
        bottom = std::max(bottom, p.y);
    }
    box_ = cv::Rect2f(left, top, right - left, bottom - top) &
           cv::Rect2f(0, 0, float(frame.gray.cols), float(frame.gray.rows));
    if (box_.width < 12 || box_.height < 12)
        return false;
    for (auto &point : landmarks_)
        point = Transform(fit, point);
    features_ = std::move(inTo);
    last_ = frame;
    return true;
}
Json DisplayTracker::Update(const std::vector<DisplayFrame> &frames, uint64_t displayId,
                            const DisplayDetection *detection)
{
    if (detection && detection->id > detection_ && detection->id <= displayId)
    {
        detection_ = detection->id;
        sourceTime_ = detection->captured;
        ready_ = true;
        active_ = false;
        for (const auto &frame : frames)
            if (frame.id == detection_)
            {
                active_ = Seed(frame, detection->geometry);
                break;
            }
    }
    for (const auto &frame : frames)
        if (active_ && frame.id > last_.id && frame.id <= displayId)
            active_ = Advance(frame);
    const DisplayFrame *display = nullptr;
    for (const auto &frame : frames)
        if (frame.id == displayId)
            display = &frame;
    if (!display || !sourceTime_ || display->captured < sourceTime_ ||
        display->captured - sourceTime_ > 1200 || !active_ || last_.id != displayId)
        active_ = false;
    Json result{{"ready", ready_},
                {"valid", active_},
                {"frameId", displayId},
                {"analysisFrameId", detection_},
                {"sourceCapturedAt", sourceTime_},
                {"boxes", Json::array()},
                {"landmarks", Json::array()}};
    if (display)
    {
        result["width"] = display->width;
        result["height"] = display->height;
    }
    if (active_)
    {
        double sx = double(last_.width) / last_.gray.cols, sy = double(last_.height) / last_.gray.rows;
        result["boxes"].push_back({box_.x * sx, box_.y * sy, box_.width * sx, box_.height * sy});
        for (auto p : landmarks_)
            result["landmarks"].push_back({p.x * sx, p.y * sy});
    }
    return result;
}
} // namespace fl::preview
