#include "fl/credentials.hpp"
#include "fl/protocol.hpp"
#include "fl/storage.hpp"
#include "status_surface.hpp"
#include <mutex>
#include <shlwapi.h>
#include <wtsapi32.h>
#include <atomic>
#include <propkey.h>
#include <wrl/client.h>
#include <functional>
namespace
{
std::atomic<long> objects = 0;
HMODULE module = nullptr;
constexpr GUID LocalUserProviderGuid{
    0xA198529B, 0x730F, 0x4089, {0xB6, 0x46, 0xA1, 0x25, 0x57, 0xF5, 0x66, 0x5E}};
HRESULT Copy(std::wstring_view s, PWSTR *out)
{
    if (!out)
        return E_POINTER;
    *out = static_cast<PWSTR>(CoTaskMemAlloc((s.size() + 1) * 2));
    if (!*out)
        return E_OUTOFMEMORY;
    memcpy(*out, s.data(), s.size() * 2);
    (*out)[s.size()] = 0;
    return S_OK;
}
const CREDENTIAL_PROVIDER_FIELD_TYPE fields[] = {CPFT_LARGE_TEXT, CPFT_SMALL_TEXT, CPFT_SUBMIT_BUTTON,
                                                 CPFT_COMMAND_LINK};
class Credential : public IConnectableCredentialProviderCredential
{
    std::atomic<ULONG> refs_{1};
    CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario_;
    fl::Handle pipe_;
    fl::Envelope request_;
    fl::Identity identity_;
    fl::Secret password_;
    mutable std::mutex uiMutex_;
    std::wstring status_ = fl::Wide(fl::Locale("provider.waiting"));
    std::string statusKey_ = "provider.waiting";
    fl::provider::DisplayState displayState_ = fl::provider::DisplayState::Waiting;
    bool selected_ = false, advised_ = false;
    fl::provider::StatusSurface surface_;
    std::wstring StatusText() const
    {
        std::lock_guard lock(uiMutex_);
        return status_;
    }
    void PublishUi() noexcept
    {
        try
        {
            fl::provider::Presentation value;
            {
                std::lock_guard lock(uiMutex_);
                value.text = status_;
                value.tone = fl::provider::StatusTone(displayState_, statusKey_);
                value.visible = fl::provider::IsVisible(displayState_, selected_, advised_);
                value.busy = displayState_ == fl::provider::DisplayState::Recognizing ||
                             displayState_ == fl::provider::DisplayState::Ready ||
                             displayState_ == fl::provider::DisplayState::Submitted;
            }
            surface_.Show(std::move(value), this);
        }
        catch (...)
        {
            surface_.Unbind();
        }
    }
    void Display(fl::provider::DisplayState state, const std::string &key)
    {
        {
            std::lock_guard lock(uiMutex_);
            displayState_ = state;
            if (statusKey_ != key)
            {
                statusKey_ = key;
                status_ = fl::Wide(fl::Locale(key));
            }
        }
        PublishUi();
    }
    bool ready_ = false;
    bool automatic_ = false;
    std::function<void()> switchToPassword_;
    std::atomic_bool cancelled_ = false;
    std::map<std::string, std::pair<GUID, std::string>> users_;

  public:
    void EnableAutomatic()
    {
        automatic_ = true;
    }
    void SetSwitch(std::function<void()> callback)
    {
        switchToPassword_ = std::move(callback);
    }
    void SetUsers(ICredentialProviderUserArray *users)
    {
        users_.clear();
        if (!users)
            return;
        DWORD count = 0;
        if (FAILED(users->GetCount(&count)))
            return;
        for (DWORD k = 0; k < count; k++)
        {
            Microsoft::WRL::ComPtr<ICredentialProviderUser> user;
            if (FAILED(users->GetAt(k, &user)))
                continue;
            PWSTR sid = nullptr, qualified = nullptr;
            GUID provider{};
            if (SUCCEEDED(user->GetSid(&sid)) && SUCCEEDED(user->GetProviderID(&provider)) &&
                SUCCEEDED(user->GetStringValue(PKEY_Identity_QualifiedUserName, &qualified)) && sid &&
                qualified)
                users_[fl::Utf8(sid)] = {provider, fl::Utf8(qualified)};
            CoTaskMemFree(sid);
            CoTaskMemFree(qualified);
        }
    }
    explicit Credential(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario) : scenario_(scenario)
    {
        objects++;
    }
    ~Credential()
    {
        surface_.Unbind();
        objects--;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id == IID_IUnknown || id == IID_ICredentialProviderCredential ||
            id == IID_IConnectableCredentialProviderCredential)
            *out = static_cast<IConnectableCredentialProviderCredential *>(this);
        if (!*out)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++refs_;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        auto n = --refs_;
        if (!n)
            delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Advise(ICredentialProviderCredentialEvents *events) override
    {
        if (!events)
            return E_POINTER;
        try
        {
            {
                std::lock_guard lock(uiMutex_);
                advised_ = true;
            }
            surface_.Bind(events, this);
            PublishUi();
            return S_OK;
        }
        catch (...)
        {
            surface_.Unbind();
            return S_OK;
        }
    }
    HRESULT STDMETHODCALLTYPE UnAdvise() override
    {
        {
            std::lock_guard lock(uiMutex_);
            advised_ = false;
        }
        surface_.Unbind();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSelected(BOOL *autologon) override
    {
        if (!autologon)
            return E_POINTER;
        *autologon = automatic_ ? TRUE : FALSE;
        bool reset = false;
        {
            std::lock_guard lock(uiMutex_);
            selected_ = true;
            reset = displayState_ == fl::provider::DisplayState::Cancelled ||
                    displayState_ == fl::provider::DisplayState::Completed;
        }
        if (reset)
            Display(fl::provider::DisplayState::Waiting, "provider.waiting");
        surface_.Select(true, this);
        PublishUi();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetDeselected() override
    {
        cancelled_ = true;
        automatic_ = false;
        {
            std::lock_guard lock(uiMutex_);
            selected_ = false;
        }
        surface_.Select(false, this);
        ready_ = false;
        password_ = fl::Secret{};
        pipe_.reset();
        bool preserveFailure = false;
        {
            std::lock_guard lock(uiMutex_);
            preserveFailure = displayState_ == fl::provider::DisplayState::Failed;
        }
        if (!preserveFailure)
            Display(fl::provider::DisplayState::Waiting, "provider.waiting");
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFieldState(DWORD id, CREDENTIAL_PROVIDER_FIELD_STATE *state,
                                            CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE *interactive) override
    {
        if (id >= 4 || !state || !interactive)
            return E_INVALIDARG;
        *state = id == 0 && !surface_.Fallback() ? CPFS_HIDDEN : CPFS_DISPLAY_IN_SELECTED_TILE;
        *interactive = CPFIS_NONE;
        if (id == 2)
        {
            std::lock_guard lock(uiMutex_);
            if (displayState_ == fl::provider::DisplayState::Recognizing ||
                displayState_ == fl::provider::DisplayState::Ready ||
                displayState_ == fl::provider::DisplayState::Submitted)
                *interactive = CPFIS_DISABLED;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStringValue(DWORD id, PWSTR *out) override
    {
        if (id >= 4)
            return E_INVALIDARG;
        return Copy(id == 0   ? fl::Wide(fl::Locale("provider.title"))
                    : id == 1 ? surface_.FieldText(StatusText())
                    : id == 2 ? fl::Wide(fl::Locale("action.recognize"))
                              : fl::Wide(fl::Locale("action.password")),
                    out);
    }
    HRESULT STDMETHODCALLTYPE GetBitmapValue(DWORD, HBITMAP *) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetCheckboxValue(DWORD, BOOL *, PWSTR *) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetSubmitButtonValue(DWORD id, DWORD *adjacent) override
    {
        if (id != 2 || !adjacent)
            return E_INVALIDARG;
        *adjacent = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetComboBoxValueCount(DWORD, DWORD *, DWORD *) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetComboBoxValueAt(DWORD, DWORD, PWSTR *) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetStringValue(DWORD, PCWSTR) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetCheckboxValue(DWORD, BOOL) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetComboBoxSelectedValue(DWORD, DWORD) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE CommandLinkClicked(DWORD id) override
    {
        if (id != 3)
            return E_INVALIDARG;
        SetDeselected();
        if (switchToPassword_)
            switchToPassword_();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Connect(IQueryContinueWithStatus *query) override
    {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        struct ComLifetime
        {
            HRESULT result;
            ~ComLifetime()
            {
                if (SUCCEEDED(result))
                    CoUninitialize();
            }
        } apartment{com};
        try
        {
            ready_ = false;
            automatic_ = false;
            cancelled_ = false;
            Display(fl::provider::DisplayState::Recognizing, "provider.preparing");
            if (query)
                query->SetStatusMessage(StatusText().c_str());
            pipe_ = fl::Connect(fl::AuthPipe);
            request_.type = fl::Message::BeginAuthentication;
            request_.request = GetTickCount64();
            request_.attempt = request_.request ? request_.request : 1;
            DWORD session = 0;
            fl::Check(ProcessIdToSessionId(GetCurrentProcessId(), &session), "ipc.session");
            request_.session = session;
            fl::SetBody(request_, {{"scenario", static_cast<int>(scenario_)}});
            fl::WriteEnvelope(pipe_.get(), request_);
            for (;;)
            {
                if (cancelled_ || (query && query->QueryContinue() != S_OK))
                    throw std::runtime_error("auth.cancelled");
                auto response = fl::ReadEnvelope(pipe_.get(), &cancelled_);
                if (response.attempt != request_.attempt || response.request != request_.request ||
                    response.session != request_.session)
                    throw std::runtime_error("ipc.correlation");
                auto body = fl::Body(response);
                if (response.type == fl::Message::Progress)
                {
                    Display(fl::provider::DisplayState::Recognizing, body.value("status", "vision.noFace"));
                    if (query)
                        query->SetStatusMessage(StatusText().c_str());
                    fl::Envelope ack = request_;
                    ack.type = fl::Message::Progress;
                    fl::SetBody(ack, fl::Json::object());
                    fl::WriteEnvelope(pipe_.get(), ack, &cancelled_);
                    continue;
                }
                if (response.type != fl::Message::AuthenticationResult || !body.value("ok", false))
                    throw std::runtime_error(body.value("error", "auth.failed"));
                identity_ = body.at("identity").get<fl::Identity>();
                if (auto found = users_.find(identity_.sid); found != users_.end())
                {
                    wchar_t guid[40]{};
                    StringFromGUID2(found->second.first, guid, 40);
                    identity_.provider = fl::Utf8(guid);
                    const auto &q = found->second.second;
                    auto split = q.find('\\');
                    if (q.starts_with("MicrosoftAccount\\"))
                    {
                        identity_.kind = fl::AccountKind::MicrosoftAccount;
                        identity_.qualified = q;
                    }
                    else if (q.starts_with("AzureAD\\"))
                        identity_.kind = fl::AccountKind::Entra;
                    else if (found->second.first == LocalUserProviderGuid && split != std::string::npos)
                    {
                        wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
                        DWORD size = ARRAYSIZE(computer);
                        fl::Check(GetComputerNameW(computer, &size), "identity.computer");
                        identity_.domain = q.substr(0, split);
                        identity_.username = q.substr(split + 1);
                        identity_.qualified = q;
                        identity_.kind = fl::Classify(identity_.domain, fl::Utf8(computer));
                    }
                }
                auto encrypted = body.at("credential").get<std::vector<BYTE>>();
                auto bytes = fl::UnprotectBytes(encrypted);
                if (bytes.size() < 2 || bytes.size() % 2 || bytes[bytes.size() - 1] ||
                    bytes[bytes.size() - 2])
                {
                    fl::Wipe(bytes);
                    throw std::runtime_error("credential.invalid");
                }
                password_ = fl::Secret(
                    std::wstring_view(reinterpret_cast<const wchar_t *>(bytes.data()), bytes.size() / 2 - 1));
                fl::Wipe(bytes);
                if (cancelled_)
                    throw std::runtime_error("auth.cancelled");
                ready_ = true;
                Display(fl::provider::DisplayState::Ready, "provider.ready");
                return S_OK;
            }
        }
        catch (const std::exception &e)
        {
            ready_ = false;
            password_ = fl::Secret{};
            pipe_.reset();
            const bool cancelled = cancelled_ || std::string_view(e.what()) == "auth.cancelled";
            Display(cancelled ? fl::provider::DisplayState::Cancelled : fl::provider::DisplayState::Failed,
                    e.what());
            if (query)
                query->SetStatusMessage(StatusText().c_str());
            return E_FAIL;
        }
    }
    HRESULT STDMETHODCALLTYPE Disconnect() override
    {
        cancelled_ = true;
        Display(fl::provider::DisplayState::Cancelled, "auth.cancelled");
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSerialization(CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE *response,
                                               CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *serialization,
                                               PWSTR *text, CREDENTIAL_PROVIDER_STATUS_ICON *icon) override
    {
        if (!response || !serialization || !text || !icon)
            return E_POINTER;
        *response = CPGSR_NO_CREDENTIAL_NOT_FINISHED;
        *serialization = {};
        *text = nullptr;
        *icon = CPSI_NONE;
        try
        {
            if (!ready_ || cancelled_)
            {
                if (cancelled_)
                {
                    ready_ = false;
                    password_ = fl::Secret{};
                }
                Copy(StatusText(), text);
                return S_OK;
            }
            fl::CredentialApis apis;
            auto packed = fl::Serialize(identity_, password_, scenario_, apis);
            password_ = fl::Secret{};
            ready_ = false;
            auto *buffer = static_cast<BYTE *>(CoTaskMemAlloc(packed.bytes.size()));
            if (!buffer)
                return E_OUTOFMEMORY;
            memcpy(buffer, packed.bytes.data(), packed.bytes.size());
            serialization->rgbSerialization = buffer;
            serialization->cbSerialization = static_cast<ULONG>(packed.bytes.size());
            serialization->ulAuthenticationPackage = packed.package;
            serialization->clsidCredentialProvider = fl::ProviderGuid;
            *response = CPGSR_RETURN_CREDENTIAL_FINISHED;
            Display(fl::provider::DisplayState::Submitted, "provider.submitted");
            return S_OK;
        }
        catch (const std::exception &e)
        {
            password_ = fl::Secret{};
            ready_ = false;
            pipe_.reset();
            Display(fl::provider::DisplayState::Failed, e.what());
            Copy(StatusText(), text);
            *icon = CPSI_ERROR;
            return S_OK;
        }
    }
    HRESULT STDMETHODCALLTYPE ReportResult(NTSTATUS result, NTSTATUS substatus, PWSTR *text,
                                           CREDENTIAL_PROVIDER_STATUS_ICON *icon) override
    {
        if (!text || !icon)
            return E_POINTER;
        *text = nullptr;
        *icon = CPSI_NONE;
        try
        {
            if (pipe_)
            {
                fl::Envelope report = request_;
                report.type = fl::Message::SubmissionResult;
                fl::SetBody(report, {{"accepted", result >= 0},
                                     {"status", static_cast<uint32_t>(result)},
                                     {"substatus", static_cast<uint32_t>(substatus)}});
                fl::WriteEnvelope(pipe_.get(), report, nullptr, 2000);
            }
        }
        catch (...)
        {
        }
        pipe_.reset();
        if (result < 0)
        {
            Display(fl::provider::DisplayState::Failed, "credential.rejected");
            *icon = CPSI_ERROR;
            return Copy(StatusText(), text);
        }
        Display(fl::provider::DisplayState::Completed, "provider.completed");
        return S_OK;
    }
};
class Provider : public ICredentialProvider, public ICredentialProviderSetUserArray
{
    std::atomic<ULONG> refs_{1};
    Credential *credential_ = nullptr;
    Microsoft::WRL::ComPtr<ICredentialProviderUserArray> users_;
    bool automaticQueried_ = false;
    bool hidden_ = false;
    Microsoft::WRL::ComPtr<ICredentialProviderEvents> events_;
    UINT_PTR eventsContext_ = 0;

  public:
    Provider()
    {
        objects++;
    }
    ~Provider()
    {
        if (credential_)
        {
            credential_->UnAdvise();
            credential_->SetSwitch({});
            credential_->Release();
        }
        objects--;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id == IID_IUnknown || id == IID_ICredentialProvider)
            *out = static_cast<ICredentialProvider *>(this);
        else if (id == IID_ICredentialProviderSetUserArray)
            *out = static_cast<ICredentialProviderSetUserArray *>(this);
        if (!*out)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++refs_;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        auto n = --refs_;
        if (!n)
            delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario, DWORD) override
    {
        if (scenario != CPUS_LOGON && scenario != CPUS_UNLOCK_WORKSTATION)
            return E_NOTIMPL;
        if (credential_)
        {
            credential_->UnAdvise();
            credential_->SetSwitch({});
            credential_->Release();
        }
        credential_ = new (std::nothrow) Credential(scenario);
        if (credential_)
        {
            credential_->SetUsers(users_.Get());
            credential_->SetSwitch([this] {
                hidden_ = true;
                if (events_)
                    events_->CredentialsChanged(eventsContext_);
            });
        }
        hidden_ = false;
        automaticQueried_ = false;
        return credential_ ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Advise(ICredentialProviderEvents *events, UINT_PTR context) override
    {
        events_ = events;
        eventsContext_ = context;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE UnAdvise() override
    {
        events_.Reset();
        if (credential_)
            credential_->UnAdvise();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFieldDescriptorCount(DWORD *n) override
    {
        if (!n)
            return E_POINTER;
        *n = 4;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFieldDescriptorAt(DWORD id,
                                                   CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR **out) override
    {
        if (!out || id >= 4)
            return E_INVALIDARG;
        *out = static_cast<CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR *>(CoTaskMemAlloc(sizeof(**out)));
        if (!*out)
            return E_OUTOFMEMORY;
        **out = {};
        (*out)->dwFieldID = id;
        (*out)->cpft = fields[id];
        const char *labelKeys[] = {"provider.title", "provider.field.status", "action.recognize",
                                   "action.password"};
        HRESULT hr = Copy(fl::Wide(fl::Locale(labelKeys[id])), &(*out)->pszLabel);
        if (FAILED(hr))
        {
            CoTaskMemFree(*out);
            *out = nullptr;
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetCredentialCount(DWORD *n, DWORD *selected, BOOL *autoLogon) override
    {
        if (!n || !selected || !autoLogon)
            return E_POINTER;
        *n = credential_ && !hidden_ ? 1 : 0;
        *selected = CREDENTIAL_PROVIDER_NO_DEFAULT;
        *autoLogon = FALSE;
        if (credential_ && !hidden_ && !automaticQueried_)
        {
            automaticQueried_ = true;
            try
            {
                auto result =
                    fl::Body(fl::Call(fl::Message::ClaimAutomaticAttempt, fl::Json::object(), 0, 500));
                if (result.value("ok", false) && result.value("allowed", false))
                {
                    *selected = 0;
                    *autoLogon = TRUE;
                    credential_->EnableAutomatic();
                }
            }
            catch (...)
            {
            }
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCredentialAt(DWORD index, ICredentialProviderCredential **out) override
    {
        if (index || !credential_ || !out)
            return E_INVALIDARG;
        *out = credential_;
        credential_->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetUserArray(ICredentialProviderUserArray *users) override
    {
        users_ = users;
        if (credential_)
            credential_->SetUsers(users);
        return S_OK;
    }
};
class Factory : public IClassFactory
{
    std::atomic<ULONG> refs_{1};

  public:
    Factory()
    {
        objects++;
    }
    ~Factory()
    {
        objects--;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != IID_IClassFactory)
            return E_NOINTERFACE;
        *out = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++refs_;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        auto n = --refs_;
        if (!n)
            delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID id, void **out) override
    {
        if (outer)
            return CLASS_E_NOAGGREGATION;
        auto *p = new (std::nothrow) Provider;
        if (!p)
            return E_OUTOFMEMORY;
        auto hr = p->QueryInterface(id, out);
        p->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override
    {
        if (lock)
            objects++;
        else
            objects--;
        return S_OK;
    }
};
std::wstring Registration()
{
    return std::wstring(
               L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\") +
           fl::ProviderGuidText;
}
void RegString(HKEY root, const std::wstring &path, const wchar_t *name, const std::wstring &value)
{
    HKEY raw = nullptr;
    LSTATUS status = RegCreateKeyExW(root, path.c_str(), 0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr,
                                     &raw, nullptr);
    if (status != ERROR_SUCCESS)
        throw std::runtime_error("deploy.registry");
    status = RegSetValueExW(raw, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()),
                            static_cast<DWORD>((value.size() + 1) * 2));
    RegCloseKey(raw);
    if (status != ERROR_SUCCESS)
        throw std::runtime_error("deploy.registry");
}
} // namespace
extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        module = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
extern "C" HRESULT WINAPI DllCanUnloadNow()
{
    return objects.load() == 0 ? S_OK : S_FALSE;
}
extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID id, void **out)
{
    if (clsid != fl::ProviderGuid)
        return CLASS_E_CLASSNOTAVAILABLE;
    auto *f = new (std::nothrow) Factory;
    if (!f)
        return E_OUTOFMEMORY;
    auto hr = f->QueryInterface(id, out);
    f->Release();
    return hr;
}
extern "C" HRESULT WINAPI DllRegisterServer()
{
    try
    {
        wchar_t path[32768];
        fl::Check(GetModuleFileNameW(module, path, 32768) > 0, "module");
        std::wstring com = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + fl::ProviderGuidText;
        RegString(HKEY_LOCAL_MACHINE, com, L"", L"FaceLogin 3");
        RegString(HKEY_LOCAL_MACHINE, com + L"\\InprocServer32", L"", path);
        RegString(HKEY_LOCAL_MACHINE, com + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
        RegString(HKEY_LOCAL_MACHINE, Registration(), L"", L"FaceLogin 3");
        return S_OK;
    }
    catch (...)
    {
        return E_FAIL;
    }
}
extern "C" HRESULT WINAPI DllUnregisterServer()
{
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, Registration().c_str());
    auto com = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + fl::ProviderGuidText;
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, com.c_str());
    return S_OK;
}
