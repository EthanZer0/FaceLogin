#pragma once
#include <string>
#include <string_view>

namespace fl
{
// Stabilizes per-frame guidance so a single detector glitch cannot overwrite the
// sign-in overlay. Authentication outcomes never pass through this filter.
class ProgressStatusGate
{
    std::string shown_;
    std::string candidate_;
    int count_ = 0;

  public:
    std::string Update(std::string_view status)
    {
        if (status == candidate_)
            ++count_;
        else
        {
            candidate_ = status;
            count_ = 1;
        }
        const bool transient =
            (status == "vision.multipleFaces" && count_ < 3) ||
            ((status == "vision.noFace" || status == "vision.noMatch") && count_ < 2);
        if (!transient)
            shown_ = status;
        else if (shown_.empty())
            shown_ = "vision.recognizing";
        return shown_;
    }
};
} // namespace fl
