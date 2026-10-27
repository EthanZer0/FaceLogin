#pragma once
#include "base.hpp"
#include <array>
#include <chrono>
#include <functional>
namespace fl
{
inline constexpr std::array<const char *, 11> AnalysisStages{
    "detectPreprocess", "detectSetup", "detectInference", "detectDecode", "detectNms",
    "alignment", "quality", "recognition", "liveness", "other", "total"};
inline Json PublicAnalysisTimings(const Json &value)
{
    Json out = Json::object();
    if (!value.is_object() || !value.contains("mode") || !value["mode"].is_string())
        return out;
    auto mode = value["mode"].get<std::string>();
    if (mode != "preview" && mode != "capture")
        return out;
    out["mode"] = mode;
    for (auto stage : AnalysisStages)
        if (value.contains(stage) && value[stage].is_number())
        {
            double ms = value[stage].get<double>();
            if (std::isfinite(ms) && ms >= 0 && ms <= 60000)
                out[stage] = ms;
        }
    return out;
}
// Sequential, non-overlapping wall-clock intervals; only returned Analyze calls are reported.
class AnalysisTimings
{
    bool enabled_;
    std::function<double()> clock_;
    double started_ = 0, checkpoint_ = 0;
    Json stages_ = Json::object();
  public:
    explicit AnalysisTimings(bool enabled, bool identity, std::function<double()> clock = [] {
        return std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }) : enabled_(enabled), clock_(std::move(clock))
    {
        if (enabled_)
        {
            started_ = checkpoint_ = clock_();
            stages_["mode"] = identity ? "capture" : "preview";
        }
    }
    void Mark(const char *name)
    {
        if (!enabled_)
            return;
        auto now = clock_();
        stages_[name] = stages_.value(name, 0.0) + std::max(0.0, now - checkpoint_);
        checkpoint_ = now;
    }
    void Complete(Json &result)
    {
        if (!enabled_)
            return;
        Mark("other");
        stages_["total"] = std::max(0.0, checkpoint_ - started_);
        result["analysisTimings"] = PublicAnalysisTimings(stages_);
    }
};
} // namespace fl
