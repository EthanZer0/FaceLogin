#pragma once
#include "fl/base.hpp"
#include <credentialprovider.h>
#include <wrl/client.h>
#include <mutex>
namespace fl::provider
{
// Independent of Provider lifetime; background callbacks use apartment-safe proxies.
class ProviderEventsBinding
{
    std::mutex mutex_;
    Microsoft::WRL::ComPtr<IGlobalInterfaceTable> git_;
    DWORD cookie_ = 0;
    UINT_PTR context_ = 0;

  public:
    ~ProviderEventsBinding()
    {
        Unbind();
    }
    void Unbind()
    {
        Microsoft::WRL::ComPtr<IGlobalInterfaceTable> git;
        DWORD cookie;
        {
            std::lock_guard lock(mutex_);
            git = std::move(git_);
            cookie = cookie_;
            cookie_ = 0;
        }
        if (git && cookie)
            git->RevokeInterfaceFromGlobal(cookie);
    }
    HRESULT Bind(ICredentialProviderEvents *events, UINT_PTR context)
    {
        Unbind();
        if (!events)
            return E_POINTER;
        Microsoft::WRL::ComPtr<IGlobalInterfaceTable> git;
        DWORD cookie = 0;
        HRESULT hr = CoCreateInstance(CLSID_StdGlobalInterfaceTable, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&git));
        if (SUCCEEDED(hr))
            hr = git->RegisterInterfaceInGlobal(events, IID_ICredentialProviderEvents, &cookie);
        if (FAILED(hr))
            return hr;
        {
            std::lock_guard lock(mutex_);
            git_ = git;
            cookie_ = cookie;
            context_ = context;
        }
        return S_OK;
    }
    bool Notify()
    {
        Microsoft::WRL::ComPtr<IGlobalInterfaceTable> git;
        DWORD cookie;
        UINT_PTR context;
        {
            std::lock_guard lock(mutex_);
            git = git_;
            cookie = cookie_;
            context = context_;
        }
        Microsoft::WRL::ComPtr<ICredentialProviderEvents> events;
        if (!git || !cookie || FAILED(git->GetInterfaceFromGlobal(cookie, IID_PPV_ARGS(&events))))
            return false;
        {
            std::lock_guard lock(mutex_);
            if (cookie_ != cookie || git_ != git)
                return false;
        }
        return SUCCEEDED(events->CredentialsChanged(context));
    }
};
} // namespace fl::provider
