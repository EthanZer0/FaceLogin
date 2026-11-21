#include "status_surface.hpp"
#include "fl/base.hpp"
#include "fl/provider_art.hpp"
#include <cstring>
#include <vector>

namespace fl::provider
{
namespace
{
bool ClientAnimationEnabled()
{
    BOOL enabled = FALSE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}
} // namespace

struct StatusOverlay::Bitmap
{
    HDC memory = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ original = nullptr;
    uint32_t *pixels = nullptr;
    OverlayLayout layout{};
    int width = 0, height = 0;
    std::vector<uint32_t> base;

    ~Bitmap()
    {
        if (original && original != HGDI_ERROR)
            SelectObject(memory, original);
        if (dib)
            DeleteObject(dib);
        if (memory)
            DeleteDC(memory);
    }

    bool Prepare(RECT monitor, UINT dpi, StatusIcon icon, std::wstring_view caption)
    {
        layout = StatusOverlayLayout(monitor, dpi, !caption.empty());
        width = layout.window.right - layout.window.left;
        height = layout.window.bottom - layout.window.top;
        if (width <= 0 || height <= 0 || width > 8192 || height > 2048)
            return false;
        HDC screen = GetDC(nullptr);
        if (!screen)
            return false;
        memory = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!memory)
            return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void *buffer = nullptr;
        dib = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &buffer, nullptr, 0);
        if (!dib || !buffer)
            return false;
        original = SelectObject(memory, dib);
        if (!original || original == HGDI_ERROR)
            return false;
        pixels = static_cast<uint32_t *>(buffer);
        base.resize(size_t(width) * height);
        if (!caption.empty() && !Caption(dpi, caption))
            return false;
        DrawStatusPortrait(base.data(), width, height, layout.mark, icon);
        return true;
    }

    bool Caption(UINT dpi, std::wstring_view caption)
    {
        std::fill_n(pixels, base.size(), 0u);
        HFONT font = CreateFontW(-MulDiv(15, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                                 L"Segoe UI");
        if (!font)
            return false;
        const auto oldFont = SelectObject(memory, font);
        if (!oldFont || oldFont == HGDI_ERROR)
        {
            DeleteObject(font);
            return false;
        }
        SetBkMode(memory, TRANSPARENT);
        SetTextColor(memory, RGB(255, 255, 255));
        RECT text = layout.caption;
        TEXTMETRICW metrics{};
        if (GetTextMetricsW(memory, &metrics))
            text.bottom = std::min(text.bottom, text.top + 2 * metrics.tmHeight);
        const int drawn = DrawTextW(memory, caption.data(), static_cast<int>(std::min<size_t>(caption.size(), 2048)),
                                    &text, DT_CENTER | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX | DT_EDITCONTROL);
        SelectObject(memory, oldFont);
        DeleteObject(font);
        GdiFlush();
        if (!drawn)
            return false;

        // GDI supplies a grayscale mask. Build premultiplied caption pixels with
        // a thin dark keyline, including where the wallpaper is nearly white.
        const int radius = std::clamp(MulDiv(1, dpi, 96), 1, 4);
        auto mask = [&](int x, int y) { return unsigned(BYTE(pixels[size_t(y) * width + x])); };
        for (int y = std::max(radius, int(text.top) - radius); y < std::min(height - radius, int(text.bottom) + radius); ++y)
            for (int x = std::max(radius, int(text.left) - radius); x < std::min(width - radius, int(text.right) + radius); ++x)
            {
                const auto foreground = mask(x, y);
                unsigned border = 0;
                for (int dy = -radius; dy <= radius; ++dy)
                    for (int dx = -radius; dx <= radius; ++dx)
                        if (dx * dx + dy * dy <= radius * radius + 1)
                            border = std::max(border, mask(x + dx, y + dy));
                const auto edge = (border * (255 - foreground) + 127) / 255;
                auto channel = [&](unsigned fill, unsigned outline) {
                    return (fill * foreground + outline * edge + 127) / 255;
                };
                base[size_t(y) * width + x] = ((foreground + edge) << 24) | (channel(241, 24) << 16) |
                                                (channel(250, 42) << 8) | channel(245, 34);
            }
        return true;
    }
};

StatusOverlay::StatusOverlay() = default;
StatusOverlay::~StatusOverlay()
{
    Destroy();
}

bool StatusOverlay::Create(HWND owner)
{
    if (Created())
        return owner_ == owner;
    if (!owner || !IsWindow(owner))
        return false;
    // A system window has no callback into our DLL after it is unloaded.
    window_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT, L"STATIC",
        L"", WS_POPUP | WS_DISABLED, 0, 0, 1, 1, owner, nullptr, nullptr, nullptr);
    if (!window_)
        return false;
    owner_ = owner;
    thread_ = GetCurrentThreadId();
    failed_ = false;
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
    visible_ = false;
    nextFrame_.reset();
    bitmap_.reset();
    motion_.Reset();
    caption_.clear();
}
void StatusOverlay::Destroy()
{
    Hide();
    const HWND old = window_;
    window_ = owner_ = nullptr;
    failed_ = false;
    if (old && IsWindow(old))
    {
        if (thread_ == GetCurrentThreadId())
            DestroyWindow(old);
        else
            PostMessageW(old, WM_CLOSE, 0, 0);
    }
    thread_ = 0;
}
bool StatusOverlay::Update(const Presentation &value)
{
    if (failed_ || !Created() || !IsWindow(owner_) || value.text.empty())
        return false;
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(owner_, MONITOR_DEFAULTTONEAREST), &monitor))
        return false;
    const UINT windowDpi = GetDpiForWindow(owner_);
    const UINT dpi = windowDpi ? windowDpi : 96;
    const bool began = !visible_ || icon_ != value.icon || attempt_ != value.attempt;
    if (began)
        motionEnabled_ = ClientAnimationEnabled();
    const auto caption = OverlayCaption(value, motionEnabled_);
    const bool changed = !bitmap_ || icon_ != value.icon || caption_ != caption ||
                         previousDpi_ != dpi || !EqualRect(&previousMonitor_, &monitor.rcMonitor);
    if (!began && !changed)
    {
        Advance();
        return !failed_;
    }
    try
    {
        if (changed)
        {
            auto bitmap = std::make_unique<Bitmap>();
            if (!bitmap->Prepare(monitor.rcMonitor, dpi, value.icon, caption))
                return false;
            bitmap_ = std::move(bitmap);
            caption_ = caption;
            previousMonitor_ = monitor.rcMonitor;
            previousDpi_ = dpi;
        }
        icon_ = value.icon;
        attempt_ = value.attempt;
        const auto now = StatusClock::now();
        if (began)
            motion_.Set(icon_, attempt_, now, motionEnabled_);
        if (!PaintFrame(now, began))
            return false;
        SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        visible_ = true;
        return true;
    }
    catch (...)
    {
        return false; // The native tile remains the fallback even if allocation fails.
    }
}
void StatusOverlay::Advance()
{
    if (!nextFrame_)
        return;
    const auto now = StatusClock::now();
    if (now < *nextFrame_)
        return;
    if (!Created() || !IsWindow(owner_) || !PaintFrame(now, false))
    {
        Hide();
        failed_ = true;
    }
}
VerifiedFeedback StatusOverlay::Feedback(uint64_t attempt) const
{
    if (failed_ || !Created() || !IsWindow(owner_))
        return VerifiedFeedback::Unavailable;
    return visible_ && icon_ == StatusIcon::Verified && attempt_ == attempt && IsWindowVisible(window_)
               ? VerifiedFeedback::Visible
               : VerifiedFeedback::Pending;
}
bool StatusOverlay::PaintFrame(StatusClock::time_point now, bool began)
{
    const auto frame = motion_.Frame(now);
    if (!Paint(frame))
        return false;
    if (frame.active)
        nextFrame_ = NextStatusFrame(began ? now : nextFrame_.value_or(now), StatusClock::now());
    else
        nextFrame_.reset();
    return true;
}
bool StatusOverlay::Paint(const StatusFrame &frame)
{
    auto &bitmap = *bitmap_;
    std::memcpy(bitmap.pixels, bitmap.base.data(), bitmap.base.size() * sizeof(uint32_t));
    DrawStatusFrame(bitmap.pixels, bitmap.width, bitmap.height, bitmap.layout.mark, icon_, frame);
    const auto &bounds = bitmap.layout.window;
    POINT destination{bounds.left, bounds.top}, source{};
    SIZE size{bitmap.width, bitmap.height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    return UpdateLayeredWindow(window_, nullptr, &destination, &size, bitmap.memory, &source, 0, &blend,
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
std::optional<StatusClock::time_point> StatusSurface::NextFrame() const
{
    std::lock_guard lock(mutex_);
    return mode_ == SurfaceMode::OverlayOnly ? overlay_.NextFrame() : std::nullopt;
}
VerifiedFeedback StatusSurface::Feedback(uint64_t attempt) const
{
    std::lock_guard lock(mutex_);
    if (!bound_ || !selected_ || !callbacksHealthy_ || !cookie_)
        return VerifiedFeedback::Unavailable;
    const auto feedback = overlay_.Feedback(attempt);
    if (feedback == VerifiedFeedback::Unavailable)
        return feedback;
    if (presentation_.attempt != attempt || presentation_.icon != StatusIcon::Verified)
        return VerifiedFeedback::Pending;
    if (mode_ == SurfaceMode::OverlayOnly)
        return feedback;
    return publishing_ ? VerifiedFeedback::Pending : VerifiedFeedback::Unavailable;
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
        mode = ResolveSurfaceMode(p.visible, p.overlayAllowed, rendered, cookie_ != 0 && callbacksHealthy_,
                                  p.nativeAllowed);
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
        mode_ = ResolveSurfaceMode(p.visible, false, false, false, p.nativeAllowed);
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
        mode = p.nativeAllowed ? SurfaceMode::NativeFallback : SurfaceMode::Hidden;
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
