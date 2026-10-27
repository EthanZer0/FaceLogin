#pragma once
#include "fl/provider_presentation.hpp"
#include <credentialprovider.h>
#include <wrl/client.h>
#include <mutex>

namespace fl::provider
{
// A system STATIC window has no callback into our DLL after it is unloaded.
class StatusOverlay
{
    HWND window_ = nullptr, owner_ = nullptr;
    DWORD thread_ = 0;
    Presentation previous_;
    RECT previousMonitor_{};
    UINT previousDpi_ = 0;

  public:
    ~StatusOverlay()
    {
        Destroy();
    }
    bool Create(HWND owner);
    bool Update(const Presentation &presentation);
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
    bool bound_ = false, selected_ = false, fallback_ = true;
    Presentation presentation_;
    bool nativeValid_ = false, nativeFallback_ = false, nativeBusy_ = false;
    std::wstring nativeText_;
    std::wstring actionText_, titleText_;
    unsigned long long binding_ = 0;
    void Publish(ICredentialProviderCredential *credential);

  public:
    StatusSurface();
    ~StatusSurface()
    {
        Unbind();
    }
    HRESULT Bind(ICredentialProviderCredentialEvents *events, ICredentialProviderCredential *credential);
    void Unbind();
    void Select(bool selected, ICredentialProviderCredential *credential);
    void Show(Presentation presentation, ICredentialProviderCredential *credential);
    bool Fallback() const;
    std::wstring FieldText(std::wstring_view fallback) const;
};
} // namespace fl::provider
