#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fl::console
{
// UI-thread only. The nonactivating tool window follows directly behind the host.
class WindowShadow
{
    HWND window_ = nullptr;
    SIZE size_{};
    UINT dpi_ = 0;
    bool active_ = false;

    static float Distance(float x, float y, float halfWidth, float halfHeight, float radius)
    {
        const float dx = std::abs(x) - halfWidth + radius;
        const float dy = std::abs(y) - halfHeight + radius;
        return std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) +
               std::min(std::max(dx, dy), 0.0f) - radius;
    }

    bool Paint(RECT host, UINT dpi, bool active)
    {
        const float scale = dpi / 96.0f;
        const int padding = MulDiv(28, dpi, 96);
        const int hostWidth = host.right - host.left, hostHeight = host.bottom - host.top;
        const int width = hostWidth + 2 * padding, height = hostHeight + 2 * padding;
        if (width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
            uint64_t(width) * height > 32 * 1024 * 1024)
            return false;
        HDC memory = CreateCompatibleDC(nullptr);
        if (!memory)
            return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void *raw = nullptr;
        const auto bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &raw, nullptr, 0);
        if (!bitmap)
        {
            DeleteDC(memory);
            return false;
        }
        const auto original = SelectObject(memory, bitmap);
        auto *pixels = static_cast<uint32_t *>(raw);
        const float halfWidth = hostWidth / (2 * scale), halfHeight = hostHeight / (2 * scale);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
            {
                const float px = (x + 0.5f - padding) / scale - halfWidth;
                const float py = (y + 0.5f - padding) / scale - halfHeight;
                const float edge = Distance(px, py, halfWidth, halfHeight, 4);
                // The host's entire rectangular footprint is transparent. This also
                // keeps the shadow from darkening its antialiased rounded corners.
                float opacity = 0;
                if (x < padding || x >= padding + hostWidth || y < padding || y >= padding + hostHeight)
                {
                    const float ambient = std::max(0.0f, Distance(px, py - 4, halfWidth, halfHeight, 4));
                    const float contact = std::max(0.0f, edge);
                    opacity = 0.12f * std::exp(-ambient * ambient / 128.0f) +
                              0.08f * std::exp(-contact * contact / 8.0f);
                }
                const auto alpha = static_cast<unsigned>(255 * opacity * (active ? 1.0f : 0.55f) + 0.5f);
                // Premultiplied neutral gray, with no colored halo.
                const auto channel = (24 * alpha + 127) / 255;
                pixels[size_t(y) * width + x] = (alpha << 24) | (channel << 16) | (channel << 8) | channel;
            }
        POINT destination{host.left - padding, host.top - padding}, source{};
        SIZE size{width, height};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        const bool painted = UpdateLayeredWindow(window_, nullptr, &destination, &size, memory,
                                                 &source, 0, &blend, ULW_ALPHA) != FALSE;
        SelectObject(memory, original);
        DeleteObject(bitmap);
        DeleteDC(memory);
        if (painted)
        {
            size_ = {hostWidth, hostHeight};
            dpi_ = dpi;
            active_ = active;
        }
        return painted;
    }

  public:
    WindowShadow() = default;
    WindowShadow(const WindowShadow &) = delete;
    WindowShadow &operator=(const WindowShadow &) = delete;
    ~WindowShadow() { Destroy(); }

    void Destroy()
    {
        if (window_)
            DestroyWindow(window_);
        window_ = nullptr;
        size_ = {};
    }

    void Sync(HWND host, bool enabled) noexcept
    {
        if (!enabled || !IsWindowVisible(host) || IsIconic(host) || IsZoomed(host))
        {
            if (window_)
                ShowWindow(window_, SW_HIDE);
            return;
        }
        if (!window_)
            window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                      L"STATIC", L"", WS_POPUP | WS_DISABLED, 0, 0, 1, 1,
                                      nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window_)
            return;
        RECT bounds{};
        if (!GetWindowRect(host, &bounds))
            return;
        const UINT dpi = std::max<UINT>(96, GetDpiForWindow(host));
        const bool active = GetForegroundWindow() == host;
        if ((size_.cx != bounds.right - bounds.left || size_.cy != bounds.bottom - bounds.top ||
             dpi_ != dpi || active_ != active) && !Paint(bounds, dpi, active))
        {
            ShowWindow(window_, SW_HIDE);
            return;
        }
        const int padding = MulDiv(28, dpi, 96);
        SetWindowPos(window_, host, bounds.left - padding, bounds.top - padding, 0, 0,
                     SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    }
};
} // namespace fl::console
