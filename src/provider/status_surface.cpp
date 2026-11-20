#include "status_surface.hpp"
#include "fl/base.hpp"
#include <cmath>
#include <cstdint>
#include <vector>

namespace fl::provider
{
namespace
{
BYTE Coverage(int x, int y, int width, int height, int radius)
{
    if ((x >= radius && x < width - radius) || (y >= radius && y < height - radius))
        return 255;
    const double cx = x < radius ? radius : width - radius, cy = y < radius ? radius : height - radius;
    int count = 0;
    for (int sy = 0; sy < 4; ++sy)
        for (int sx = 0; sx < 4; ++sx)
        {
            const double dx = x + (sx + .5) / 4 - cx, dy = y + (sy + .5) / 4 - cy;
            if (dx * dx + dy * dy <= double(radius) * radius)
                ++count;
        }
    return BYTE((count * 255 + 8) / 16);
}
BYTE Premultiply(BYTE value, BYTE alpha)
{
    return BYTE((unsigned(value) * alpha + 127) / 255);
}
struct IconPoint
{
    float x, y;
};
void Stroke(std::uint32_t *pixels, int width, int height, IconPoint start, IconPoint end,
            float radius, COLORREF color, float opacity = 1.0f)
{
    const float dx = end.x - start.x, dy = end.y - start.y;
    const float lengthSquared = dx * dx + dy * dy;
    const float fringe = radius + 0.5f;
    const int left = std::max(0, int(std::floor(std::min(start.x, end.x) - fringe)));
    const int right = std::min(width, int(std::ceil(std::max(start.x, end.x) + fringe)));
    const int top = std::max(0, int(std::floor(std::min(start.y, end.y) - fringe)));
    const int bottom = std::min(height, int(std::ceil(std::max(start.y, end.y) + fringe)));
    auto blend = [](BYTE base, BYTE accent, float alpha) {
        return unsigned(std::lround(base + (accent - base) * alpha));
    };
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x)
        {
            const float px = x + 0.5f - start.x, py = y + 0.5f - start.y;
            const float along = std::clamp((px * dx + py * dy) / lengthSquared, 0.0f, 1.0f);
            const float sx = px - along * dx, sy = py - along * dy;
            const float alpha = std::clamp(fringe - std::sqrt(sx * sx + sy * sy), 0.0f, 1.0f) * opacity;
            auto &pixel = pixels[size_t(y) * width + x];
            pixel = (pixel & 0xff000000u) |
                    (blend(BYTE(pixel >> 16), GetRValue(color), alpha) << 16) |
                    (blend(BYTE(pixel >> 8), GetGValue(color), alpha) << 8) |
                    blend(BYTE(pixel), GetBValue(color), alpha);
        }
}
void DrawStatusIcon(std::uint32_t *pixels, int width, int height, UINT dpi, StatusIcon icon,
                    COLORREF color, float progress)
{
    const float scale = float(dpi) / 96.0f;
    const float centerX = 20.0f * scale, centerY = float(height) / 2.0f;
    auto point = [&](float x, float y) {
        return IconPoint{centerX + x * scale, centerY + y * scale};
    };
    if (icon == StatusIcon::Scan || progress < 1.0f)
    {
        const float extent = icon == StatusIcon::Scan ? 9.5f - 2.0f * progress : 7.5f - 3.0f * progress;
        const float opacity = icon == StatusIcon::Scan ? 1.0f : (1.0f - progress) * 0.6f;
        for (float sx : {-1.0f, 1.0f})
            for (float sy : {-1.0f, 1.0f})
            {
                auto corner = point(sx * extent, sy * extent);
                Stroke(pixels, width, height, point(sx * (extent - 4.0f), sy * extent), corner,
                       scale, color, opacity);
                Stroke(pixels, width, height, corner, point(sx * extent, sy * (extent - 4.0f)),
                       scale, color, opacity);
            }
    }
    if (icon == StatusIcon::Verified)
    {
        // Form a readable check on the first frame because LogonUI can take over at any moment.
        const float size = 0.86f + 0.14f * progress;
        auto joint = point(-1.75f * size, 4.0f * size);
        Stroke(pixels, width, height, point(-6.0f * size, 0.0f), joint, 1.25f * scale, color);
        Stroke(pixels, width, height, joint, point(6.75f * size, -4.5f * size), 1.25f * scale, color);
    }
}
bool ClientAnimationEnabled()
{
    BOOL enabled = FALSE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}
struct Canvas
{
    HDC screen = GetDC(nullptr), memory = nullptr;
    HBITMAP bitmap = nullptr;
    HFONT font = nullptr;
    HGDIOBJ oldBitmap = nullptr, oldFont = nullptr;
    Canvas()
    {
        if (screen)
            memory = CreateCompatibleDC(screen);
    }
    ~Canvas()
    {
        if (oldBitmap)
            SelectObject(memory, oldBitmap);
        if (oldFont)
            SelectObject(memory, oldFont);
        if (bitmap)
            DeleteObject(bitmap);
        if (font)
            DeleteObject(font);
        if (memory)
            DeleteDC(memory);
        if (screen)
            ReleaseDC(nullptr, screen);
    }
};
} // namespace
bool StatusOverlay::Create(HWND owner)
{
    if (Created())
        return owner_ == owner;
    if (!owner || !IsWindow(owner))
        return false;
    // Created only by Advise/SetSelected on the LogonUI binding thread.
    window_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT, L"STATIC",
        L"", WS_POPUP | WS_DISABLED, 0, 0, 1, 1, owner, nullptr, nullptr, nullptr);
    if (!window_)
        return false;
    owner_ = owner;
    thread_ = GetCurrentThreadId();
    previous_ = {};
    return true;
}
void StatusOverlay::Reveal()
{
    if (Created())
        ShowWindowAsync(window_, SW_SHOWNOACTIVATE);
}
void StatusOverlay::Hide()
{
    if (Created())
        ShowWindowAsync(window_, SW_HIDE);
    previous_.visible = false;
    animating_ = false;
}
void StatusOverlay::Destroy()
{
    HWND old = window_;
    window_ = nullptr;
    owner_ = nullptr;
    previous_ = {};
    animating_ = false;
    if (!old || !IsWindow(old))
        return;
    ShowWindowAsync(old, SW_HIDE);
    if (thread_ == GetCurrentThreadId())
        DestroyWindow(old);
    else
        PostMessageW(old, WM_CLOSE, 0, 0);
    thread_ = 0;
}
bool StatusOverlay::Update(const Presentation &value)
{
    if (!Created() || !IsWindow(owner_))
        return false;
    if (!value.visible || value.text.empty())
    {
        Hide();
        return true;
    }
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(owner_, MONITOR_DEFAULTTONEAREST), &monitor))
        return false;
    UINT dpi = GetDpiForWindow(owner_);
    if (!dpi)
        dpi = 96;
    if (previous_.visible && previous_.text == value.text && previous_.tone == value.tone &&
        previous_.icon == value.icon &&
        previousDpi_ == dpi && EqualRect(&previousMonitor_, &monitor.rcMonitor))
    {
        Advance();
        return true;
    }
    const auto now = GetTickCount64();
    if (!previous_.visible || previous_.icon != value.icon)
    {
        motionStart_ = now;
        animating_ = IconMotionDuration(value.icon) != 0 && ClientAnimationEnabled();
    }
    const float progress = IconMotionProgress(value.icon, now - motionStart_, animating_);
    if (!Paint(value, monitor.rcMonitor, dpi, progress))
    {
        animating_ = false;
        return false;
    }
    SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    lastFrame_ = now;
    animating_ = progress < 1.0f;
    previous_ = value;
    previousMonitor_ = monitor.rcMonitor;
    previousDpi_ = dpi;
    return true;
}
void StatusOverlay::Advance()
{
    if (!animating_)
        return;
    const auto now = GetTickCount64();
    if (now - lastFrame_ < 24)
        return;
    if (!Created() || !IsWindow(owner_))
    {
        animating_ = false;
        return;
    }
    const float progress = IconMotionProgress(previous_.icon, now - motionStart_, true);
    animating_ = Paint(previous_, previousMonitor_, previousDpi_, progress) && progress < 1.0f;
    lastFrame_ = now;
}
bool StatusOverlay::Paint(const Presentation &value, RECT monitor, UINT dpi, float progress)
{
    Canvas canvas;
    if (!canvas.screen || !canvas.memory)
        return false;
    canvas.font =
        CreateFontW(-MulDiv(14, dpi, 72), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (!canvas.font)
        return false;
    canvas.oldFont = SelectObject(canvas.memory, canvas.font);
    RECT measured{};
    DrawTextW(canvas.memory, value.text.c_str(), -1, &measured, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    RECT bounds = OverlayBounds(monitor, dpi, measured.right - measured.left);
    int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    // Bound allocation even on malformed/extreme display metrics.
    if (width <= 0 || height <= 0 || width > 8192 || height > 2048)
        return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void *pixels = nullptr;
    canvas.bitmap = CreateDIBSection(canvas.memory, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!canvas.bitmap || !pixels)
        return false;
    canvas.oldBitmap = SelectObject(canvas.memory, canvas.bitmap);
    auto *argb = static_cast<std::uint32_t *>(pixels);
    const int radius = std::min({MulDiv(10, dpi, 96), width / 2, height / 2});
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            argb[size_t(y) * width + x] = (unsigned(Coverage(x, y, width, height, radius)) << 24) | 0x1f242c;
    if (value.icon == StatusIcon::Accent)
    {
        auto accent = CreateSolidBrush(Accent(value.tone));
        if (!accent)
            return false;
        RECT line{MulDiv(18, dpi, 96), MulDiv(15, dpi, 96), MulDiv(22, dpi, 96), height - MulDiv(15, dpi, 96)};
        FillRect(canvas.memory, &line, accent);
        DeleteObject(accent);
    }
    else
        DrawStatusIcon(argb, width, height, dpi, value.icon, Accent(value.tone), progress);
    SetBkMode(canvas.memory, TRANSPARENT);
    SetTextColor(canvas.memory, RGB(248, 250, 252));
    RECT text{MulDiv(38, dpi, 96), 0, width - MulDiv(20, dpi, 96), height};
    DrawTextW(canvas.memory, value.text.c_str(), -1, &text,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            auto &p = argb[size_t(y) * width + x];
            const BYTE a = Coverage(x, y, width, height, radius);
            p = (unsigned(a) << 24) | (unsigned(Premultiply(BYTE(p >> 16), a)) << 16) |
                (unsigned(Premultiply(BYTE(p >> 8), a)) << 8) | Premultiply(BYTE(p), a);
        }
    POINT destination{bounds.left, bounds.top}, source{};
    SIZE size{width, height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 226, AC_SRC_ALPHA};
    return UpdateLayeredWindow(window_, canvas.screen, &destination, &size, canvas.memory, &source, 0, &blend,
                               ULW_ALPHA) != FALSE;
}
HRESULT StatusSurface::Bind(ICredentialProviderCredentialEvents *events)
{
    Unbind();
    if (!events)
        return E_POINTER;
    HWND owner = nullptr;
    events->OnCreatingWindow(&owner);
    Microsoft::WRL::ComPtr<IGlobalInterfaceTable> git;
    DWORD cookie = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_StdGlobalInterfaceTable, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&git))))
        git->RegisterInterfaceInGlobal(events, IID_ICredentialProviderCredentialEvents, &cookie);
    {
        std::lock_guard lock(mutex_);
        git_ = git;
        cookie_ = cookie;
        owner_ = cookie ? owner : nullptr;
        bound_ = true;
        callbacksHealthy_ = true;
        mode_ = SurfaceMode::NativeFallback;
        if (selected_ && owner_)
            overlay_.Create(owner_);
    }
    // Rendering and Events2 failures must not prevent native password/PIN fallback.
    return S_OK;
}
void StatusSurface::Unbind()
{
    Microsoft::WRL::ComPtr<IGlobalInterfaceTable> git;
    DWORD cookie = 0;
    {
        std::lock_guard lock(mutex_);
        ++binding_;
        nativeValid_ = false;
        nativeText_.clear();
        bound_ = false;
        mode_ = SurfaceMode::Hidden;
        owner_ = nullptr;
        overlay_.Destroy();
        git = std::move(git_);
        cookie = cookie_;
        cookie_ = 0;
    }
    if (git && cookie)
        git->RevokeInterfaceFromGlobal(cookie);
}
void StatusSurface::Select(bool selected)
{
    {
        std::lock_guard lock(mutex_);
        selected_ = selected;
        if (selected && bound_ && owner_)
            overlay_.Create(owner_);
        if (!selected)
            overlay_.Destroy();
    }
}
void StatusSurface::Show(Presentation presentation, ICredentialProviderCredential *credential)
{
    {
        std::lock_guard lock(mutex_);
        if (presentation.serial < presentation_.serial)
            return;
        presentation_ = std::move(presentation);
    }
    Publish(credential);
}
SurfaceMode StatusSurface::Mode() const
{
    std::lock_guard lock(mutex_);
    return mode_;
}
bool StatusSurface::Animating() const
{
    std::lock_guard lock(mutex_);
    return mode_ == SurfaceMode::OverlayOnly && overlay_.Animating();
}
void StatusSurface::Advance()
{
    std::lock_guard lock(mutex_);
    if (mode_ == SurfaceMode::OverlayOnly)
        overlay_.Advance();
}
HWND StatusSurface::Owner() const
{
    std::lock_guard lock(mutex_);
    return owner_;
}
void StatusSurface::Publish(ICredentialProviderCredential *credential)
{
    dirty_ = true;
    if (publishing_.exchange(true))
        return;
    try
    {
        do
        {
            dirty_ = false;
            PublishOnce(credential);
        } while (dirty_.exchange(false));
    }
    catch (...)
    {
        publishing_ = false;
        throw;
    }
    publishing_ = false;
    if (dirty_.exchange(false))
        Publish(credential);
}
void StatusSurface::PublishOnce(ICredentialProviderCredential *credential)
{
    Presentation p;
    Microsoft::WRL::ComPtr<IGlobalInterfaceTable> git;
    DWORD cookie = 0;
    unsigned long long binding;
    SurfaceMode mode;
    {
        std::lock_guard lock(mutex_);
        p = presentation_;
        p.visible = p.visible && selected_ && bound_;
        const bool rendered = p.visible && p.overlayAllowed && callbacksHealthy_ && overlay_.Update(p);
        mode = ResolveSurfaceMode(p.visible, p.overlayAllowed, rendered, cookie_ != 0 && callbacksHealthy_);
        if (mode != SurfaceMode::OverlayOnly)
            overlay_.Hide();
        if (!bound_)
        {
            mode_ = SurfaceMode::Hidden;
            return;
        }
        if (nativeValid_ && mode_ == mode && nativeText_ == p.text && nativeBusy_ == p.busy)
            return;
        git = git_;
        cookie = cookie_;
        binding = binding_;
    }
    Microsoft::WRL::ComPtr<ICredentialProviderCredentialEvents> events;
    if (!git || !cookie || FAILED(git->GetInterfaceFromGlobal(cookie, IID_PPV_ARGS(&events))))
    {
        std::lock_guard lock(mutex_);
        overlay_.Hide();
        mode_ = SurfaceMode::NativeFallback;
        return;
    }
    {
        std::lock_guard lock(mutex_);
        if (!bound_ || binding_ != binding)
            return;
    }
    Microsoft::WRL::ComPtr<ICredentialProviderCredentialEvents2> events2;
    events.As(&events2);
    auto apply = [&](SurfaceMode target) {
        HRESULT grouped = events2 ? events2->BeginFieldUpdates() : E_NOINTERFACE;
        bool ok = !events2 || SUCCEEDED(grouped);
        ok = SUCCEEDED(events->SetFieldString(credential, 1, p.text.c_str())) && ok;
        for (DWORD id = 0; id < 4; ++id)
            ok = SUCCEEDED(events->SetFieldState(
                     credential, id,
                     target == SurfaceMode::NativeFallback ? CPFS_DISPLAY_IN_SELECTED_TILE : CPFS_HIDDEN)) &&
                 ok;
        ok = SUCCEEDED(
                 events->SetFieldInteractiveState(credential, 2, p.busy ? CPFIS_DISABLED : CPFIS_NONE)) &&
             ok;
        if (SUCCEEDED(grouped))
            ok = SUCCEEDED(events2->EndFieldUpdates()) && ok;
        return ok;
    };
    bool ok = apply(mode);
    if (!ok)
    {
        // Never display the overlay alongside partially hidden native controls.
        {
            std::lock_guard lock(mutex_);
            overlay_.Hide();
            callbacksHealthy_ = false;
        }
        mode = SurfaceMode::NativeFallback;
        apply(mode);
    }
    {
        std::lock_guard lock(mutex_);
        if (bound_ && binding_ == binding)
        {
            if (presentation_.serial != p.serial)
            {
                overlay_.Hide();
                dirty_ = true;
                return;
            }
            mode_ = mode;
            nativeValid_ = ok;
            nativeText_ = p.text;
            nativeBusy_ = p.busy;
            if (mode == SurfaceMode::OverlayOnly && ok)
                overlay_.Reveal();
            else
                overlay_.Hide();
        }
    }
}
} // namespace fl::provider
