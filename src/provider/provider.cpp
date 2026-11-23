#include "fl/credentials.hpp"
#include "fl/login_entry.hpp"
#include "fl/protocol.hpp"
#include "fl/storage.hpp"
#include "status_surface.hpp"
#include "provider_events.hpp"
#include "fl/provider_attempt.hpp"
#include "fl/provider_input.hpp"
#include "fl/provider_thread.hpp"
#include "fl/provider_diagnostics.hpp"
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
std::atomic_uint64_t credentialSequence = 0;
HMODULE module = nullptr;
std::wstring LocalizedStatus(const std::string &key)
{
    auto text = fl::Locale(key);
    if (text == key)
        text = fl::Locale("provider.error");
    return fl::Wide(text);
}
struct ComApartment
{
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComApartment()
    {
        if (SUCCEEDED(result))
            CoUninitialize();
    }
};
DWORD WaitForPresentation(HANDLE wake, HANDLE frameTimer, std::optional<fl::provider::StatusClock::time_point> frame,
                          DWORD refreshWait)
{
    if (!frame || !refreshWait)
        return WaitForSingleObject(wake, refreshWait);
    const auto remaining = *frame - fl::provider::StatusClock::now();
    if (remaining <= fl::provider::StatusClock::duration::zero())
        return WaitForSingleObject(wake, 0);

    const auto frameWait = std::chrono::ceil<std::chrono::milliseconds>(remaining).count();
    if (frameTimer && remaining < std::chrono::milliseconds(refreshWait))
    {
        using TimerTicks = std::chrono::duration<LONGLONG, std::ratio<1, 10'000'000>>;
        LARGE_INTEGER due{};
        due.QuadPart = -std::chrono::ceil<TimerTicks>(remaining).count();
        if (SetWaitableTimer(frameTimer, &due, 0, nullptr, nullptr, FALSE))
        {
            // A state change or cancellation takes priority when both handles are signaled.
            const HANDLE events[] = {wake, frameTimer};
            const auto wait = WaitForMultipleObjects(2, events, FALSE, refreshWait);
            if (wait != WAIT_FAILED)
                return wait;
        }
    }
    return WaitForSingleObject(wake, std::min(refreshWait, static_cast<DWORD>(frameWait)));
}
static_assert(static_cast<int>(fl::provider::Phase::Failed) ==
              static_cast<int>(fl::provider::DisplayState::Failed));
static_assert(static_cast<int>(fl::provider::Phase::Cancelled) ==
              static_cast<int>(fl::provider::DisplayState::Cancelled));
static_assert(static_cast<int>(fl::provider::Phase::Completed) ==
              static_cast<int>(fl::provider::DisplayState::Completed));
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
class Credential : public ICredentialProviderCredential
{
    std::atomic<ULONG> refs_{1};
    const uint64_t credentialId_ = ++credentialSequence;
    CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario_;
    mutable std::mutex control_;
    bool selected_ = false, advised_ = false, inputAvailable_ = false, inputActive_ = false;
    bool keyboardAttempt_ = false;
    uint64_t presentationSerial_ = 0;
    uint64_t activation_ = 0, notified_ = 0;
    uint64_t tracedNotify_ = 0, tracedNotifyBinding_ = UINT64_MAX;
    fl::provider::LoginActivation login_; // Guarded by control_.
    uint64_t tracedAttempt_ = UINT64_MAX;
    fl::provider::Phase tracedPhase_ = fl::provider::Phase::Waiting;
    std::string serializationReason_;
    void TraceLocked(const char *event, const char *reason = "callback") noexcept
    {
        try { fl::provider::WriteLifecycleTrace(fl::provider::LifecycleTrace(login_, runner_.Snapshot(),
            activation_, selected_, advised_, scenario_, event, reason, credentialId_)); } catch (...) {}
    }
    void SerializationTraceLocked(const char *reason)
    {
        if (serializationReason_ != reason)
        {
            serializationReason_ = reason;
            TraceLocked("provider.serialization", reason);
        }
    }
    fl::provider::UserMap users_;
    std::function<void()> switchToPassword_;
    std::shared_ptr<fl::provider::ProviderEventsBinding> providerEvents_;
    fl::provider::StatusSurface surface_;
    fl::provider::InputMonitor input_;
    struct Dispatch
    {
        std::atomic_bool stopped = false;
        fl::Handle wake{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
        fl::Handle initialized{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        std::atomic_bool healthy = false;
    };
    std::atomic<std::shared_ptr<Dispatch>> dispatch_;
    fl::provider::AttemptRunner runner_{[this] { QueueUi(); }};
    fl::provider::VerifiedHold verifiedHold_; // Guarded by control_.
    std::optional<fl::provider::CredentialData> submitted_;
    std::shared_ptr<void> Hold()
    {
        AddRef();
        return {this, [](void *p) { static_cast<Credential *>(p)->Release(); }};
    }
    void QueueUi() noexcept
    {
        auto dispatch = dispatch_.load();
        if (dispatch && !dispatch->stopped)
            SetEvent(dispatch->wake.get());
    }
    std::wstring StatusText() const
    {
        const auto snapshot = runner_.Snapshot();
        return LocalizedStatus(fl::provider::StatusKey(snapshot.status,
                                                     static_cast<fl::provider::DisplayState>(snapshot.phase)));
    }
    DWORD FeedbackWaitLocked(uint64_t attempt, ULONGLONG now)
    {
        auto dispatch = dispatch_.load();
        const auto feedback = login_.UseSurface(selected_) && advised_ && inputAvailable_ && inputActive_ &&
                                      dispatch && dispatch->healthy && !dispatch->stopped
                                  ? surface_.Feedback(attempt)
                                  : fl::provider::VerifiedFeedback::Unavailable;
        return verifiedHold_.Remaining(attempt, now, feedback);
    }
    void PublishUi() noexcept
    {
        try
        {
            fl::provider::AttemptSnapshot snapshot;
            fl::provider::Presentation value;
            bool surfaceActive;
            {
                std::lock_guard lock(control_);
                snapshot = runner_.Snapshot();
                if (tracedAttempt_ != snapshot.id || tracedPhase_ != snapshot.phase)
                {
                    tracedAttempt_ = snapshot.id;
                    tracedPhase_ = snapshot.phase;
                    TraceLocked("provider.phase", "changed");
                }
                value.serial = ++presentationSerial_;
                surfaceActive = login_.UseSurface(selected_);
                value.overlayAllowed = inputAvailable_ && inputActive_;
                value.visible = fl::provider::IsVisible(static_cast<fl::provider::DisplayState>(snapshot.phase),
                                                        surfaceActive, advised_, value.overlayAllowed);
            }
            auto state = static_cast<fl::provider::DisplayState>(snapshot.phase);
            value.attempt = snapshot.id;
            // Preserve the check while changing the caption to reflect the Windows handoff.
            value.nativeAllowed = state != fl::provider::DisplayState::Submitted;
            const auto key = value.nativeAllowed ? fl::provider::StatusKey(snapshot.status, state) : "provider.signingIn";
            value.text = LocalizedStatus(key);
            value.icon = fl::provider::IconForState(state, fl::provider::StatusTone(state, key));
            if (state == fl::provider::DisplayState::Failed && snapshot.status == "credential.rejected")
                value.overlayAllowed = false;
            value.busy = snapshot.phase == fl::provider::Phase::Recognizing ||
                         snapshot.phase == fl::provider::Phase::Ready ||
                         snapshot.phase == fl::provider::Phase::Submitted;

            if (value.overlayAllowed && snapshot.phase == fl::provider::Phase::Waiting)
                value.overlayText = fl::Wide(fl::Locale("provider.keyboardWaiting"));
            else if (value.overlayAllowed && value.icon == fl::provider::StatusIcon::Scan)
                value.overlayText = fl::Wide(fl::Locale("provider.scanning"));
            else if (value.overlayAllowed && value.icon == fl::provider::StatusIcon::Blink)
                value.overlayText = fl::Wide(fl::Locale("provider.blinkPrompt"));
            else if (value.overlayAllowed && snapshot.phase == fl::provider::Phase::Failed &&
                     snapshot.status == "vision.timeout")
                value.overlayText = fl::Wide(fl::Locale("provider.keyboardTimeout"));
            surface_.Select(surfaceActive);
            surface_.Show(std::move(value), this);
        }
        catch (...)
        {
            surface_.Unbind();
        }
    }
    void StopDispatch()
    {
        auto old = dispatch_.exchange({});
        if (old)
        {
            old->stopped = true;
            SetEvent(old->wake.get());
        }
    }
    void StartDispatch()
    {
        StopDispatch();
        auto state = std::make_shared<Dispatch>();
        if (!state->wake || !state->initialized)
            return;
        dispatch_.store(state);
        if (!fl::provider::LaunchRetainedThread([this, state, lifetime = Hold()] {
                ComApartment apartment;
                const auto com = apartment.result;
                state->healthy = SUCCEEDED(com);
                SetEvent(state->initialized.get());
                if (SUCCEEDED(com))
                {
                    fl::Handle frameTimer{CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                                 TIMER_MODIFY_STATE | SYNCHRONIZE)};
                    auto nextRefresh = GetTickCount64() + 100;
                    ULONGLONG notifyAfter = 0;
                    while (!state->stopped)
                    {
                        const auto frame = surface_.NextFrame();
                        const auto now = GetTickCount64();
                        const auto nextUpdate = notifyAfter ? std::min(nextRefresh, notifyAfter) : nextRefresh;
                        const DWORD refreshWait = nextUpdate > now ? DWORD(nextUpdate - now) : 0;
                        const auto wait = WaitForPresentation(state->wake.get(), frameTimer.get(), frame, refreshWait);
                        if (state->stopped)
                            break;
                        if ((wait == WAIT_TIMEOUT || wait == WAIT_OBJECT_0 + 1) && GetTickCount64() < nextUpdate)
                        {
                            surface_.Advance();
                            continue;
                        }
                        PublishUi();
                        nextRefresh = GetTickCount64() + 100;
                        notifyAfter = 0;
                        bool notify = false;
                        uint64_t generation;
                        {
                            std::lock_guard lock(control_);
                            generation = activation_;
                            auto snapshot = runner_.Snapshot();
                            if (login_.UseSurface(selected_) && advised_ && snapshot.phase == fl::provider::Phase::Ready &&
                                notified_ != snapshot.id)
                            {
                                const auto checkedAt = GetTickCount64();
                                const auto remaining = login_.UseSurface(selected_) ? FeedbackWaitLocked(snapshot.id, checkedAt) : 0;
                                if (remaining)
                                    notifyAfter = checkedAt + remaining;
                                else
                                {
                                    notified_ = snapshot.id;
                                    notify = true;
                                    if (tracedNotify_ != snapshot.id || tracedNotifyBinding_ != activation_)
                                    {
                                        tracedNotify_ = snapshot.id;
                                        tracedNotifyBinding_ = activation_;
                                        TraceLocked("provider.notify", "ready");
                                    }
                                }
                            }
                        }
                        if (notify && !state->stopped && !providerEvents_->Notify())
                        {
                            std::lock_guard lock(control_);
                            if (generation == activation_)
                                notified_ = 0;
                        }
                    }
                }
            }))
        {
            dispatch_.store({});
            return;
        }
        if (WaitForSingleObject(state->initialized.get(), 500) != WAIT_OBJECT_0 || !state->healthy)
            StopDispatch();
    }
    void StartTask(std::optional<uint64_t> generation = {}, bool keyboard = false, bool automatic = false)
    {
        std::lock_guard lock(control_);
        if (!advised_ || (generation && *generation != activation_) ||
            (automatic ? !login_.CanStart(advised_, runner_.Snapshot()) : !login_.UseSurface(selected_)))
            return;
        bool started = runner_.Start(
            [scenario = scenario_, users = users_](std::atomic_bool &cancel,
                                                   const fl::provider::ProgressCallback &progress) {
                return fl::provider::AuthenticateWithBroker(scenario, users, cancel, progress);
            },
            Hold());
        if (started)
        {
            keyboardAttempt_ = keyboard;
            serializationReason_.clear();
            if (automatic) login_.Started();
            else
            {
                login_.armed = login_.automaticAttempt = false;
                login_.claimTried = true;
            }
            TraceLocked("provider.started", automatic ? "automatic" : "manual");
        }
        QueueUi();
    }
    void StartInput()
    {
        input_.Stop();
        HWND owner = surface_.Owner();
        uint64_t generation;
        {
            std::lock_guard lock(control_);
            generation = ++activation_;
            inputAvailable_ = inputActive_ = false;
            if (!login_.CanSubmit(selected_, advised_))
                return;
        }
        if (!owner)
            return;
        if (!dispatch_.load())
            StartDispatch();
        if (!dispatch_.load())
            return;
        fl::provider::InputCallbacks callbacks;
        callbacks.permissions = [this, generation] {
            std::lock_guard lock(control_);
            if (generation != activation_ || !login_.CanSubmit(selected_, advised_))
                return std::pair{false, false};
            auto s = runner_.Snapshot();
            return std::pair{!s.running && (s.phase == fl::provider::Phase::Waiting ||
                                            s.phase == fl::provider::Phase::Failed ||
                                            s.phase == fl::provider::Phase::Cancelled),
                             s.phase == fl::provider::Phase::Recognizing ||
                                 s.phase == fl::provider::Phase::Ready};
        };
        callbacks.context = [this, generation](fl::provider::InputContext context) {
            {
                std::lock_guard lock(control_);
                if (generation != activation_)
                    return;
                if (inputActive_ && !context.active)
                {
                    auto phase = runner_.Snapshot().phase;
                    if (phase == fl::provider::Phase::Recognizing || phase == fl::provider::Phase::Ready)
                        runner_.Cancel();
                }
                inputAvailable_ = context.available;
                inputActive_ = context.active;
            }
            QueueUi();
        };
        callbacks.action = [this, generation](fl::provider::InputAction action) {
            // Serialize activation validation with cancellation. StartTask performs its own selection check.
            {
                std::lock_guard lock(control_);
                if (generation != activation_ || !login_.CanSubmit(selected_, advised_))
                    return;
            }
            if (action == fl::provider::InputAction::Start)
                StartTask(generation, true);
            else if (action == fl::provider::InputAction::Cancel)
            {
                std::lock_guard lock(control_);
                if (generation == activation_ && login_.CanSubmit(selected_, advised_))
                    runner_.Cancel();
            }
        };
        input_.Start(owner, std::move(callbacks), Hold());
    }
    void StartAutomatic()
    {
        uint64_t generation;
        bool start;
        {
            std::lock_guard lock(control_);
            const auto snapshot = runner_.Snapshot();
            if (!advised_ || !login_.AutoFlow(snapshot.phase)) return;
            start = login_.CanStart(advised_, snapshot);
            generation = activation_;
        }
        // A rebind before SetSelected must restore presentation/Ready delivery
        // even when the one-shot attempt is already running and cannot restart.
        if (!dispatch_.load()) StartDispatch();
        if (start)
        {
            StartTask(generation, false, true);
            StartInput();
            PublishUi();
        }
    }

  public:
    bool ReadyForAuto()
    {
        std::lock_guard lock(control_);
        const auto snapshot = runner_.Snapshot();
        return login_.UseSurface(selected_) && snapshot.phase == fl::provider::Phase::Ready &&
               !FeedbackWaitLocked(snapshot.id, GetTickCount64());
    }
    bool Automatic() const
    {
        std::lock_guard lock(control_);
        return login_.AutoFlow(runner_.Snapshot().phase);
    }
    void RefreshLoginEntry()
    {
        const auto state = fl::login_entry::Read();
        DWORD session = WTSGetActiveConsoleSessionId(), processSession = MAXDWORD;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &processSession) || processSession != session)
            session = MAXDWORD;
        std::lock_guard lock(control_);
        const bool previouslyBound = login_.generation != 0;
        const bool previouslyActive = login_.entry;
        if (login_.Observe(state, session, scenario_))
        {
            if (previouslyBound)
            {
                runner_.Cancel();
                submitted_.reset();
            }
            TraceLocked("provider.entry", "changed");
        }
        else if (previouslyActive && !login_.entry)
        {
            runner_.Cancel();
            TraceLocked("provider.entry", "completed");
        }
    }
    void EnsureAutomaticClaim()
    {
        uint64_t generation, revision, attempt;
        DWORD session;
        {
            std::lock_guard lock(control_);
            if (!login_.CanClaim(runner_.Snapshot().phase)) return;
            login_.claimTried = true; // Reserve locally before releasing control_ for IPC.
            generation = login_.generation;
            session = login_.session;
            revision = login_.revocation;
            attempt = runner_.Snapshot().id;
        }
        bool allowed = false, available = true;
        try
        {
            const auto result = fl::Body(fl::Call(fl::Message::ClaimAutomaticAttempt,
                {{"generation", generation}, {"session", session}}, 0, 1500));
            allowed = result.value("allowed", false);
        }
        catch (...) { available = false; }
        std::lock_guard lock(control_);
        const auto current = runner_.Snapshot();
        if (!login_.AcceptsClaim(generation, session, revision) || current.id != attempt ||
            current.phase != fl::provider::Phase::Waiting)
        {
            TraceLocked("provider.claim", "contextChanged");
            return;
        }
        login_.Claimed(allowed);
        TraceLocked("provider.claim", !available ? "unavailable" : allowed ? "allowed" : "denied");
    }
    void SetSwitch(std::function<void()> callback)
    {
        switchToPassword_ = std::move(callback);
    }
    void SetUsers(ICredentialProviderUserArray *users)
    {
        fl::provider::UserMap values;
        DWORD count = 0;
        if (users && SUCCEEDED(users->GetCount(&count)))
            for (DWORD k = 0; k < count; ++k)
            {
                Microsoft::WRL::ComPtr<ICredentialProviderUser> user;
                if (FAILED(users->GetAt(k, &user)))
                    continue;
                PWSTR sid = nullptr, qualified = nullptr;
                GUID provider{};
                if (SUCCEEDED(user->GetSid(&sid)) && SUCCEEDED(user->GetProviderID(&provider)) &&
                    SUCCEEDED(user->GetStringValue(PKEY_Identity_QualifiedUserName, &qualified)) && sid &&
                    qualified)
                    values[fl::Utf8(sid)] = {provider, fl::Utf8(qualified)};
                CoTaskMemFree(sid);
                CoTaskMemFree(qualified);
            }
        std::lock_guard lock(control_);
        users_ = std::move(values);
    }
    void Shutdown()
    {
        UnAdvise();
        std::lock_guard lock(control_);
        login_.Deselect();
        runner_.Cancel();
        submitted_.reset();
        TraceLocked("provider.shutdown");
    }
    Credential(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario,
               std::shared_ptr<fl::provider::ProviderEventsBinding> events)
        : scenario_(scenario), providerEvents_(std::move(events))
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
        if (id == IID_IUnknown || id == IID_ICredentialProviderCredential)
            *out = static_cast<ICredentialProviderCredential *>(this);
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
        UnAdvise();
        RefreshLoginEntry();
        EnsureAutomaticClaim();
        {
            std::lock_guard lock(control_);
            advised_ = true;
            TraceLocked("provider.advise");
        }
        surface_.Bind(events);
        StartInput();
        PublishUi();
        StartAutomatic();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE UnAdvise() override
    {
        {
            std::lock_guard lock(control_);
            advised_ = false;
            TraceLocked("provider.unadvise");
            notified_ = 0;
            inputAvailable_ = inputActive_ = false;
            ++activation_;
            // LogonUI may detach/rebind callbacks while re-enumerating after
            // CredentialsChanged. This is not a deselection or cancellation:
            // preserve Ready (bounded by its TTL) and pending ReportResult data.
        }
        input_.Stop();
        StopDispatch();
        surface_.Unbind();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSelected(BOOL *autologon) override
    {
        if (!autologon)
            return E_POINTER;
        RefreshLoginEntry();
        bool newlySelected;
        {
            std::lock_guard lock(control_);
            newlySelected = !selected_;
            selected_ = true;
            // A pre-selection Ready notification selects the tile. Allow a
            // second notification after its verified feedback has been shown.
            if (newlySelected) notified_ = 0;
            login_.selection = fl::provider::TileSelection::Selected;
            TraceLocked("provider.selected");
        }
        runner_.ResetCompleted();
        EnsureAutomaticClaim();
        *autologon = Automatic() || ReadyForAuto();
        surface_.Select(true);
        if (newlySelected)
            StartInput();
        PublishUi();
        StartAutomatic();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetDeselected() override
    {
        {
            std::lock_guard lock(control_);
            selected_ = false;
            inputAvailable_ = inputActive_ = false;
            ++activation_;
            login_.Deselect();
            TraceLocked("provider.deselected");
            auto state = runner_.Snapshot();
            if (state.phase != fl::provider::Phase::Failed && state.phase != fl::provider::Phase::Completed)
                runner_.Cancel();
            submitted_.reset();
        }
        input_.Stop();
        StopDispatch();
        surface_.Select(false);
        PublishUi();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFieldState(DWORD id, CREDENTIAL_PROVIDER_FIELD_STATE *state,
                                            CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE *interactive) override
    {
        if (id >= 4 || !state || !interactive)
            return E_INVALIDARG;
        *state = surface_.Mode() == fl::provider::SurfaceMode::NativeFallback ? CPFS_DISPLAY_IN_SELECTED_TILE
                                                                              : CPFS_HIDDEN;
        auto phase = runner_.Snapshot().phase;
        *interactive =
            id == 2 && (phase == fl::provider::Phase::Recognizing || phase == fl::provider::Phase::Ready ||
                        phase == fl::provider::Phase::Submitted)
                ? CPFIS_DISABLED
                : CPFIS_NONE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStringValue(DWORD id, PWSTR *out) override
    {
        if (id >= 4)
            return E_INVALIDARG;
        return Copy(id == 0   ? fl::Wide(fl::Locale("provider.title"))
                    : id == 1 ? StatusText()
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
        StartAutomatic();
        try
        {
            std::optional<fl::provider::CredentialData> data;
            uint64_t generation;
            {
                std::lock_guard lock(control_);
                if (!login_.CanSubmit(selected_, advised_))
                {
                    SerializationTraceLocked(!advised_ ? "unadvised" : "notSelected");
                    return S_OK;
                }
                HWND owner = surface_.Owner();
                if (keyboardAttempt_ && owner && !fl::provider::CheckInputContext(owner).active)
                {
                    runner_.Cancel();
                    SerializationTraceLocked("inputInactive");
                    return S_OK;
                }
                generation = activation_;
                const auto snapshot = runner_.Snapshot();
                if (snapshot.phase == fl::provider::Phase::Ready &&
                    !FeedbackWaitLocked(snapshot.id, GetTickCount64()))
                    data = runner_.Consume();
                if (!data) SerializationTraceLocked(snapshot.phase == fl::provider::Phase::Ready ? "feedbackPending" : "notReady");
            }
            if (!data)
            {
                QueueUi();
                return S_OK;
            }
            fl::CredentialApis apis;
            auto packed = fl::Serialize(data->identity, data->password, scenario_, apis);
            data->password = fl::Secret{};
            std::lock_guard lock(control_);
            if (!login_.CanSubmit(selected_, advised_) || generation != activation_)
            {
                runner_.Complete(false);
                SerializationTraceLocked("bindingChanged");
                return S_OK;
            }
            HWND owner = surface_.Owner();
            if (keyboardAttempt_ && owner && !fl::provider::CheckInputContext(owner).active)
            {
                runner_.Complete(false, "provider.cancelled");
                SerializationTraceLocked("inputInactive");
                return S_OK;
            }
            submitted_ = std::move(data);
            auto *buffer = static_cast<BYTE *>(CoTaskMemAlloc(packed.bytes.size()));
            if (!buffer)
                throw std::bad_alloc();
            memcpy(buffer, packed.bytes.data(), packed.bytes.size());
            serialization->rgbSerialization = buffer;
            serialization->cbSerialization = static_cast<ULONG>(packed.bytes.size());
            serialization->ulAuthenticationPackage = packed.package;
            serialization->clsidCredentialProvider = fl::ProviderGuid;
            *response = CPGSR_RETURN_CREDENTIAL_FINISHED;
            SerializationTraceLocked("returned");
            QueueUi();
            return S_OK;
        }
        catch (const std::exception &error)
        {
            {
                std::lock_guard lock(control_);
                submitted_.reset();
                SerializationTraceLocked("failed");
            }
            runner_.Complete(false, error.what());
            PublishUi();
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
        std::optional<fl::provider::CredentialData> submitted;
        {
            std::lock_guard lock(control_);
            TraceLocked("provider.report", result >= 0 ? "accepted" : "rejected");
            submitted = std::move(submitted_);
            submitted_.reset();
        }
        try
        {
            if (submitted && submitted->pipe)
            {
                auto report = submitted->request;
                report.type = fl::Message::SubmissionResult;
                fl::SetBody(report, {{"accepted", result >= 0},
                                     {"status", static_cast<uint32_t>(result)},
                                     {"substatus", static_cast<uint32_t>(substatus)}});
                fl::WriteEnvelope(submitted->pipe.get(), report, nullptr, 2000);
            }
        }
        catch (...)
        {
        }
        runner_.Complete(result >= 0);
        PublishUi();
        QueueUi();
        if (result < 0)
        {
            *icon = CPSI_ERROR;
            return Copy(StatusText(), text);
        }
        return S_OK;
    }
};
class Provider : public ICredentialProvider, public ICredentialProviderSetUserArray
{
    std::atomic<ULONG> refs_{1};
    Credential *credential_ = nullptr;
    Microsoft::WRL::ComPtr<ICredentialProviderUserArray> users_;
    bool hidden_ = false;
    std::shared_ptr<fl::provider::ProviderEventsBinding> events_ =
        std::make_shared<fl::provider::ProviderEventsBinding>();
    CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario_ = CPUS_INVALID;
    DWORD session_ = 0;

  public:
    Provider()
    {
        objects++;
    }
    ~Provider()
    {
        events_->Unbind();
        if (credential_)
        {
            credential_->Shutdown();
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
        DWORD session = 0;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &session))
            return HRESULT_FROM_WIN32(GetLastError());
        if (credential_ && scenario_ == scenario && session_ == session)
        {
            credential_->RefreshLoginEntry();
            return S_OK;
        }
        if (credential_)
        {
            credential_->Shutdown();
            credential_->SetSwitch({});
            credential_->Release();
        }
        scenario_ = scenario;
        session_ = session;
        credential_ = new (std::nothrow) Credential(scenario, events_);
        if (credential_)
        {
            credential_->SetUsers(users_.Get());
            credential_->SetSwitch([this] {
                hidden_ = true;
                events_->Notify();
            });
            credential_->RefreshLoginEntry();
        }
        hidden_ = false;
        return credential_ ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION *) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Advise(ICredentialProviderEvents *events, UINT_PTR context) override
    {
        return events_->Bind(events, context);
    }
    HRESULT STDMETHODCALLTYPE UnAdvise() override
    {
        events_->Unbind();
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
        if (credential_ && !hidden_)
            credential_->RefreshLoginEntry();
        // Match the original provider: the face tile is always the
        // provider-local default. Auto-logon is authorized only by the
        // service-generated login-entry generation.
        *selected = *n ? 0 : CREDENTIAL_PROVIDER_NO_DEFAULT;
        *autoLogon = credential_ && !hidden_ &&
                             credential_->Automatic()
                         ? TRUE
                         : FALSE;
        if (credential_ && !hidden_ && credential_->ReadyForAuto())
        {
            *selected = 0;
            *autoLogon = TRUE;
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
