#pragma once
#include <windows.h>
#include <algorithm>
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
    Accent,
    Scan,
    Verified
};
constexpr StatusIcon IconForState(DisplayState state)
{
    switch (state)
    {
    case DisplayState::Recognizing:
        return StatusIcon::Scan;
    case DisplayState::Ready:
        return StatusIcon::Verified;
    default:
        return StatusIcon::Accent;
    }
}
constexpr DWORD IconMotionDuration(StatusIcon icon)
{
    switch (icon)
    {
    case StatusIcon::Scan:
        return 220;
    case StatusIcon::Verified:
        return 160;
    default:
        return 0;
    }
}
inline float IconMotionProgress(StatusIcon icon, ULONGLONG elapsed, bool enabled)
{
    const auto duration = IconMotionDuration(icon);
    if (!enabled || elapsed >= duration)
        return 1.0f;
    const float remaining = 1.0f - float(elapsed) / float(duration);
    return 1.0f - remaining * remaining * remaining;
}
enum class SurfaceMode
{
    Hidden,
    OverlayOnly,
    NativeFallback
};
inline SurfaceMode ResolveSurfaceMode(bool visible, bool input, bool rendered, bool callbacks)
{
    return !visible                         ? SurfaceMode::Hidden
           : input && rendered && callbacks ? SurfaceMode::OverlayOnly
                                            : SurfaceMode::NativeFallback;
}
struct Presentation
{
    uint64_t serial = 0;
    std::wstring text;
    Tone tone = Tone::Neutral;
    StatusIcon icon = StatusIcon::Accent;
    bool visible = false;
    bool busy = false;
    bool overlayAllowed = false;
};
inline bool IsVisible(DisplayState state, bool selected, bool advised)
{
    return selected && advised && state != DisplayState::Submitted && state != DisplayState::Cancelled &&
           state != DisplayState::Completed;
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
    if (state == DisplayState::Ready)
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
inline COLORREF Accent(Tone tone)
{
    switch (tone)
    {
    case Tone::Progress:
    case Tone::Success:
        return RGB(16, 169, 121);
    case Tone::Guidance:
        return RGB(231, 174, 67);
    case Tone::Error:
        return RGB(225, 93, 93);
    default:
        return RGB(132, 145, 166);
    }
}
inline RECT OverlayBounds(RECT monitor, UINT dpi, int measuredTextWidth)
{
    if (!dpi)
        dpi = 96;
    auto scale = [dpi](int dip) { return MulDiv(dip, dpi, 96); };
    const LONG screenWidth = std::max<LONG>(1, monitor.right - monitor.left);
    const LONG screenHeight = std::max<LONG>(1, monitor.bottom - monitor.top);
    const LONG maxWidth = std::max<LONG>(
        1, std::min<LONG>(scale(720), screenWidth - std::min<LONG>(scale(48), screenWidth - 1)));
    const LONG width = std::clamp<LONG>(std::max(0, measuredTextWidth) + scale(74),
                                        std::min<LONG>(scale(260), maxWidth), maxWidth);
    const LONG height = std::min<LONG>(scale(52), screenHeight);
    const LONG left = monitor.left + (screenWidth - width) / 2,
               top = monitor.top + (screenHeight - height) / 2;
    return {left, top, left + width, top + height};
}
} // namespace fl::provider
