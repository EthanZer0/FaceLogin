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
    bool visible = false;
    bool busy = false;
    bool overlayAllowed = false;
};
inline bool IsVisible(DisplayState state, bool selected, bool advised)
{
    return selected && advised && state != DisplayState::Submitted && state != DisplayState::Cancelled &&
           state != DisplayState::Completed;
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
        status == "vision.tooSmall" || status == "vision.lighting" || status == "vision.blurry" ||
        status == "liveness.waiting")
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
