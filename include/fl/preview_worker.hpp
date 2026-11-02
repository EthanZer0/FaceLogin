#pragma once
#include "vision.hpp"
#include "capture.hpp"
#include "preview.hpp"
namespace fl
{
struct PreviewInput
{
    uint64_t id = 0, captured = 0;
    cv::Mat pixels;
    Json metrics = Json::object();
};
struct PreviewBackend
{
    std::function<PreviewInput(std::atomic_bool &)> next;
    std::function<void()> load;
    std::function<Json(const cv::Mat &, const std::string &, bool)> analyze;
    std::function<Json(const Json &, std::atomic_bool &)> exchange;
};
void RunPreviewEngine(const Json &config, const PreviewBackend &backend,
                      int analysisPriority = THREAD_PRIORITY_BELOW_NORMAL);
void RunPreview(HANDLE pipe, const Json &config);
} // namespace fl
