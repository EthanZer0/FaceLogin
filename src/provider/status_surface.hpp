#pragma once
#include "fl/provider_presentation.hpp"
#include "fl/verified_feedback.hpp"
#include <credentialprovider.h>
#include <wrl/client.h>
#include <mutex>
#include <atomic>
#include <memory>
#include <optional>

namespace fl::provider
{
// A system STATIC window has no callback into our DLL after it is unloaded.
class StatusOverlay
{
    struct Bitmap;
    HWND window_ = nullptr, owner_ = nullptr;
    DWORD thread_ = 0;
    std::unique_ptr<Bitmap> bitmap_;
    StatusMotion motion_;
    StatusIcon icon_ = StatusIcon::Waiting;
    uint64_t attempt_ = 0;
    std::wstring caption_;
    RECT previousMonitor_{};
    UINT previousDpi_ = 0;
    std::optional<StatusClock::time_point> nextFrame_;
    bool visible_ = false, motionEnabled_ = false, failed_ = false;
    bool Paint(const StatusFrame &frame);
    bool PaintFrame(StatusClock::time_point now, bool began);

  public:
    StatusOverlay();
    ~StatusOverlay();
    bool Create(HWND owner);
    bool Update(const Presentation &presentation);
    std::optional<StatusClock::time_point> NextFrame() const { return nextFrame_; }
    VerifiedFeedback Feedback(uint64_t attempt) const;
    void Advance();
    void Reveal();
    void Hide();
    void Destroy();
    bool Created() const
    {
        return window_ && IsWindow(window_);
    }
};

// UI callbacks are marshalled through the GIT; no raw apartment callback is used by Connect().
class StatusSurface
{
    mutable std::mutex mutex_;
    StatusOverlay overlay_;
    Microsoft::WRL::ComPtr<IGlobalInterfaceTable> git_;
    DWORD cookie_ = 0;
    HWND owner_ = nullptr;
    std::atomic_bool publishing_ = false, dirty_ = false;
    bool callbacksHealthy_ = true;
    void PublishOnce(ICredentialProviderCredential *credential);
    bool bound_ = false, selected_ = false;
    Presentation presentation_;
    SurfaceMode mode_ = SurfaceMode::NativeFallback;
    bool nativeValid_ = false, nativeBusy_ = false;
    std::wstring nativeText_;
    unsigned long long binding_ = 0;
    void Publish(ICredentialProviderCredential *credential);

  public:
    StatusSurface() = default;
    ~StatusSurface()
    {
        Unbind();
    }
    HRESULT Bind(ICredentialProviderCredentialEvents *events);
    void Unbind();
    void Select(bool selected);
    void Show(Presentation presentation, ICredentialProviderCredential *credential);
    std::optional<StatusClock::time_point> NextFrame() const;
    VerifiedFeedback Feedback(uint64_t attempt) const;
    void Advance();
    SurfaceMode Mode() const;
    HWND Owner() const;
};
} // namespace fl::provider
