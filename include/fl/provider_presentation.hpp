#pragma once
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace fl::provider
{
enum class DisplayState
{
    Waiting,
    Recognizing,
    Ready,
    Submitted,
    Failed,
    Cancelled,
    Completed
};
enum class Tone
{
    Neutral,
    Progress,
    Guidance,
    Success,
    Error
};
enum class StatusIcon
{
    Waiting,
    Scan,
    Guidance,
    Verified,
    Retry
};
constexpr StatusIcon IconForState(DisplayState state, Tone tone)
{
    switch (state)
    {
    case DisplayState::Recognizing:
        return tone == Tone::Guidance ? StatusIcon::Guidance : StatusIcon::Scan;
    case DisplayState::Ready:
    case DisplayState::Submitted:
        return StatusIcon::Verified;
    case DisplayState::Failed:
    case DisplayState::Cancelled:
        return StatusIcon::Retry;
    default:
        return StatusIcon::Waiting;
    }
}
struct StatusFrame
{
    float extent = 42.0f, cornersAlpha = 1.0f, scanY = 80.5f, retryAngle = 0.0f, retryAlpha = 1.0f;
    bool active = false;
};
using StatusClock = std::chrono::steady_clock;
inline constexpr auto StatusFrameInterval = std::chrono::microseconds(16'667);

inline StatusClock::time_point NextStatusFrame(StatusClock::time_point deadline, StatusClock::time_point now)
{
    if (deadline > now)
        return deadline;
    // Stay on the same cadence when a draw runs late, skipping missed frames.
    return deadline + StatusFrameInterval * (1 + (now - deadline) / StatusFrameInterval);
}

class StatusMotion
{
    static constexpr StatusClock::duration ScanPeriod = std::chrono::milliseconds(1800);
    StatusIcon icon_ = StatusIcon::Waiting;
    uint64_t attempt_ = 0;
    StatusClock::time_point start_{};
    StatusClock::duration scanOffset_{};
    bool enabled_ = false, resumed_ = false;

    static float Smooth(float t) { return t * t * (3.0f - 2.0f * t); }

  public:
    void Set(StatusIcon icon, uint64_t attempt, StatusClock::time_point now, bool enabled)
    {
        if (icon_ == icon && attempt_ == attempt && enabled_ == enabled)
            return;
        resumed_ = attempt_ == attempt && icon_ == StatusIcon::Guidance && icon == StatusIcon::Scan;
        if (attempt_ == attempt && icon_ == StatusIcon::Scan && icon == StatusIcon::Guidance)
            scanOffset_ = (now - start_ + scanOffset_) % ScanPeriod;
        else if (!resumed_)
            scanOffset_ = {};
        icon_ = icon;
        attempt_ = attempt;
        start_ = now;
        enabled_ = enabled;
    }
    StatusFrame Frame(StatusClock::time_point now) const
    {
        using namespace std::chrono_literals;
        const auto elapsed = now - start_;
        auto progress = [&](StatusClock::duration duration) {
            return enabled_ ? Smooth(float(std::min(elapsed, duration).count()) / float(duration.count())) : 1.0f;
        };
        StatusFrame result;
        switch (icon_)
        {
        case StatusIcon::Scan:
        {
            const float phase = float(((elapsed + scanOffset_) % ScanPeriod).count()) / float(ScanPeriod.count());
            result.scanY = enabled_ ? 53.0f + 55.0f * Smooth(1.0f - std::abs(2.0f * phase - 1.0f)) : 80.5f;
            result.extent = resumed_ ? 38.0f : 42.0f - 4.0f * progress(220ms);
            result.active = enabled_;
            break;
        }
        case StatusIcon::Guidance:
            result.extent = 38.0f;
            break;
        case StatusIcon::Verified:
        {
            const float p = progress(160ms);
            result.extent = 38.0f - 7.0f * p;
            result.cornersAlpha = 0.64f * (1.0f - p);
            result.active = enabled_ && elapsed < 160ms;
            break;
        }
        case StatusIcon::Retry:
        {
            const float p = progress(180ms);
            result.retryAngle = -60.0f * (1.0f - p);
            result.retryAlpha = 0.65f + 0.35f * p;
            result.active = enabled_ && elapsed < 180ms;
            break;
        }
        default:
            break;
        }
        return result;
    }
};
enum class SurfaceMode
{
    Hidden,
    OverlayOnly,
    NativeFallback
};
inline SurfaceMode ResolveSurfaceMode(bool visible, bool input, bool rendered, bool callbacks, bool nativeAllowed = true)
{
    if (!visible)
        return SurfaceMode::Hidden;
    if (input && rendered && callbacks)
        return SurfaceMode::OverlayOnly;
    return nativeAllowed ? SurfaceMode::NativeFallback : SurfaceMode::Hidden;
}
struct Presentation
{
    uint64_t serial = 0;
    uint64_t attempt = 0;
    std::wstring text;
    std::wstring overlayText;
    StatusIcon icon = StatusIcon::Waiting;
    bool visible = false;
    bool busy = false;
    bool overlayAllowed = false;
    bool nativeAllowed = true;
};
inline bool IsVisible(DisplayState state, bool selected, bool advised, bool overlayActive = false)
{
    return selected && advised && state != DisplayState::Completed &&
           (state != DisplayState::Submitted || overlayActive);
}
// Never expose internal transport/worker exception text in LogonUI. Only these
// namespaces are allowed to reach Locale(); everything else maps to a generic
// retryable message. Diagnostic detail stays in the broker log.
inline std::string StatusKey(std::string_view status)
{
    const auto end = status.find_first_of(":;");
    std::string key(status.substr(0, end));
    if (key.empty())
        return "provider.waiting";
    // The vision worker reports model loading and camera warm-up as separate
    // progress frames. In LogonUI they are one initialization phase; keep the
    // overlay text stable instead of cycling through three messages.
    if (key == "model.loading" || key == "camera.warming")
        return "provider.preparing";
    for (std::string_view prefix : {"provider.", "vision.", "liveness.", "camera.", "model.", "identity.",
                                    "enrollment.", "credential."})
        if (key.starts_with(prefix))
            return key;
    if (key == "ipc.timeout" || key == "ipc.denied" || key == "ipc.adminRequired" ||
        key == "ipc.transfer" || key == "ipc.result" || key == "ipc.disconnected")
        return key;
    if (key == "auth.cancelled" || key == "auth.sessionChanged")
        return key;
    if (key == "account.missing" || key == "store.corrupt" || key == "store.emptyState")
        return "provider.accountRepair";
    if (key == "auth.sessionOwner")
        return "provider.ownerUnavailable";
    if (key.starts_with("store."))
        return "provider.storageUnavailable";
    if (key == "service.unavailable")
        return key;
    return "provider.error";
}
inline Tone StatusTone(DisplayState state, std::string_view status)
{
    if (state == DisplayState::Failed)
        return Tone::Error;
    if (state == DisplayState::Ready || state == DisplayState::Submitted)
        return Tone::Success;
    if (state != DisplayState::Recognizing)
        return Tone::Neutral;
    if (status == "vision.noFace" || status == "vision.noMatch" || status == "vision.multipleFaces" ||
        status == "vision.tooSmall" || status == "vision.blurry" || status == "liveness.waiting" ||
        status == "liveness.blinkPrompt" || status == "liveness.antispoofPrompt" ||
        status == "liveness.antispoofFailed")
        return Tone::Guidance;
    return Tone::Progress;
}
inline std::wstring_view OverlayCaption(const Presentation &value, bool motionEnabled)
{
    if (value.icon == StatusIcon::Scan && motionEnabled)
        return {};
    return value.overlayText.empty() ? std::wstring_view(value.text) : std::wstring_view(value.overlayText);
}
struct OverlayLayout
{
    RECT window{}, mark{}, caption{};
};
inline OverlayLayout StatusOverlayLayout(RECT monitor, UINT dpi, bool hasCaption)
{
    if (!dpi)
        dpi = 96;
    auto scale = [dpi](int dip) { return MulDiv(dip, dpi, 96); };
    const LONG screenWidth = monitor.right - monitor.left, screenHeight = monitor.bottom - monitor.top;
    const LONG margin = scale(12), captionHeight = scale(44);
    // Reserve space for the caption even when scanning hides it, so the mark does not jump.
    const LONG side = std::min<LONG>({scale(160), screenWidth - 2 * margin,
                                     screenHeight - 2 * margin - captionHeight});
    if (side < scale(64))
        return {};
    const LONG width = hasCaption ? std::min<LONG>(scale(440), screenWidth - 2 * margin) : side;
    const LONG captionTop = MulDiv(side, 137, 160);
    const LONG height = hasCaption ? std::max(side, captionTop + captionHeight) : side;
    const LONG left = monitor.left + (screenWidth - width) / 2;
    const LONG top = std::min(monitor.top + (screenHeight - side) / 2, monitor.bottom - margin - captionTop - captionHeight);
    const LONG markLeft = monitor.left + (screenWidth - side) / 2 - left;
    return {{left, top, left + width, top + height}, {markLeft, 0, markLeft + side, side},
            hasCaption ? RECT{margin, captionTop, width - margin, captionTop + captionHeight} : RECT{}};
}
} // namespace fl::provider
