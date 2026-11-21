#pragma once
#include <algorithm>
#include <cstdint>

namespace fl::provider
{
enum class VerifiedFeedback
{
    Unavailable,
    Pending,
    Visible
};

class VerifiedHold
{
    enum class Phase
    {
        Pending,
        Visible,
        Released
    };
    static constexpr uint32_t RevealBudget = 64;
    static constexpr uint32_t HoldDuration = 240;
    static constexpr uint32_t RevealPoll = 16;
    uint64_t attempt_ = 0, deadline_ = 0;
    Phase phase_ = Phase::Released;

  public:
    uint32_t Remaining(uint64_t attempt, uint64_t now, VerifiedFeedback feedback)
    {
        if (attempt != attempt_)
        {
            attempt_ = attempt;
            deadline_ = now + RevealBudget;
            phase_ = Phase::Pending;
        }
        if (phase_ == Phase::Released)
            return 0;
        if (feedback == VerifiedFeedback::Unavailable || now >= deadline_ ||
            (phase_ == Phase::Visible && feedback != VerifiedFeedback::Visible))
        {
            phase_ = Phase::Released;
            return 0;
        }
        if (phase_ == Phase::Pending && feedback == VerifiedFeedback::Visible)
        {
            phase_ = Phase::Visible;
            deadline_ = now + HoldDuration;
        }
        const auto remaining = static_cast<uint32_t>(deadline_ - now);
        return phase_ == Phase::Pending ? std::min(RevealPoll, remaining) : remaining;
    }
};
} // namespace fl::provider
