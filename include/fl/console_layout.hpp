#pragma once
#include <windows.h>
#include <algorithm>
#include <optional>

namespace fl::console
{
inline constexpr DWORD WindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
inline HRGN RoundedWindowRegion(SIZE size, UINT dpi)
{
    const int diameter = MulDiv(8, dpi ? dpi : 96, 96);
    return CreateRoundRectRgn(0, 0, size.cx + 1, size.cy + 1, diameter, diameter);
}
inline SIZE WindowFrame(UINT dpi, bool customTitleBar)
{
    RECT frame{};
    if (!customTitleBar)
        AdjustWindowRectExForDpi(&frame, WindowStyle, FALSE, 0, dpi ? dpi : 96);
    return {frame.right - frame.left, frame.bottom - frame.top};
}

inline RECT WindowBounds(RECT work, UINT dpi, SIZE frame, std::optional<POINT> origin = std::nullopt)
{
    if (!dpi) dpi = 96;
    const LONG margin = MulDiv(12, dpi, 96);
    const LONG availableWidth = std::max<LONG>(1, work.right - work.left);
    const LONG availableHeight = std::max<LONG>(1, work.bottom - work.top);
    const LONG mx = std::min(margin, (availableWidth - 1) / 2);
    const LONG my = std::min(margin, (availableHeight - 1) / 2);
    const LONG width = std::min<LONG>(MulDiv(800, dpi, 96) + frame.cx, availableWidth - 2 * mx);
    const LONG height = std::min<LONG>(MulDiv(800, dpi, 96) + frame.cy, availableHeight - 2 * my);
    const LONG left = origin ? std::clamp(origin->x, work.left + mx, work.right - mx - width)
                             : work.left + (availableWidth - width) / 2;
    const LONG top = origin ? std::clamp(origin->y, work.top + my, work.bottom - my - height)
                            : work.top + (availableHeight - height) / 2;
    return {left, top, left + width, top + height};
}
}
