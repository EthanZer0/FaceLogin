#include "fl/auth_budget.hpp"
#include "fl/auth_performance.hpp"
#include "fl/provider_attempt.hpp"
#include "fl/provider_thread.hpp"
#include "fl/credentials.hpp"
#include "fl/storage.hpp"
#include <condition_variable>
#include <mutex>
#include <chrono>

namespace fl::provider
{
namespace
{
void AcknowledgeTerminal(HANDLE pipe, const Envelope &request, std::atomic_bool &cancel)
{
    // The failure frame stays the source of truth even if the receipt cannot be
    // written. The broker has its own bounded wait and will log a missing ACK.
    try
    {
        Envelope ack = request;
        ack.type = Message::AttemptResultAck;
        SetBody(ack, Json::object());
        WriteEnvelope(pipe, ack, &cancel, auth::TerminalAckMs);
    }
    catch (...)
    {
    }
}
} // namespace
struct AttemptRunner::State
{
    mutable std::mutex mutex;
    std::condition_variable condition;
    AttemptSnapshot snapshot;
    struct Operation
    {
        std::atomic_bool cancelled = false;
        uint64_t id = 0;
    };
    std::shared_ptr<Operation> operation;
    std::optional<CredentialData> result;
    std::chrono::steady_clock::time_point expiry;
    std::function<void()> changed;
};
AttemptRunner::AttemptRunner(std::function<void()> changed) : state_(std::make_shared<State>())
{
    state_->changed = std::move(changed);
}
AttemptRunner::~AttemptRunner()
{
    std::lock_guard lock(state_->mutex);
    state_->changed = {};
    if (state_->operation)
        state_->operation->cancelled = true;
    state_->result.reset();
    state_->condition.notify_all();
}
bool AttemptRunner::Start(AuthenticationBackend backend, std::shared_ptr<void> lifetime, uint32_t ttl)
{
    auto state = state_;
    auto operation = std::make_shared<State::Operation>();
    {
        std::lock_guard lock(state->mutex);
        if (state->snapshot.running || state->snapshot.phase == Phase::Ready ||
            state->snapshot.phase == Phase::Submitted || state->snapshot.phase == Phase::Completed)
            return false;
        operation->id = ++state->snapshot.id;
        state->operation = operation;
        state->snapshot.phase = Phase::Recognizing;
        state->snapshot.status = "provider.preparing";
        state->snapshot.running = true;
        state->snapshot.terminal = false;
    }
    bool started = LaunchRetainedThread([state, operation, backend = std::move(backend),
                                         lifetime = std::move(lifetime), ttl] {
        auto changed = [state] {
            std::function<void()> call;
            {
                std::lock_guard lock(state->mutex);
                call = state->changed;
            }
            if (call)
                call();
        };
        try
        {
            auto result = backend(operation->cancelled, [state, operation, changed](const std::string &text) {
                {
                    std::lock_guard lock(state->mutex);
                    if (operation->cancelled || state->operation != operation ||
                        state->snapshot.terminal)
                        return;
                    state->snapshot.status = text;
                }
                changed();
            });
            {
                std::lock_guard lock(state->mutex);
                if (operation->cancelled || state->operation != operation)
                    throw std::runtime_error("auth.cancelled");
                result.readyAt = GetTickCount64();
                state->result.emplace(std::move(result));
                state->snapshot.phase = Phase::Ready;
                state->snapshot.status = "provider.ready";
                state->expiry = std::chrono::steady_clock::now() + std::chrono::milliseconds(ttl);
            }
            changed();
            std::unique_lock lock(state->mutex);
            state->condition.wait_until(lock, state->expiry, [&] {
                return operation->cancelled || state->snapshot.phase != Phase::Ready;
            });
            if (state->snapshot.phase == Phase::Ready && state->operation == operation)
            {
                state->result.reset();
                state->snapshot.phase = Phase::Failed;
                state->snapshot.status = "provider.expired";
                state->snapshot.terminal = true;
            }
        }
        catch (const std::exception &error)
        {
            std::lock_guard lock(state->mutex);
            if (!operation->cancelled && state->operation == operation)
            {
                state->result.reset();
                state->snapshot.phase = Phase::Failed;
                state->snapshot.status = error.what();
                state->snapshot.terminal = true;
            }
        }
        catch (...)
        {
            std::lock_guard lock(state->mutex);
            if (!operation->cancelled && state->operation == operation)
            {
                state->result.reset();
                state->snapshot.phase = Phase::Failed;
                state->snapshot.status = "auth.failed";
                state->snapshot.terminal = true;
            }
        }
        {
            std::lock_guard lock(state->mutex);
            if (state->operation == operation)
            {
                state->snapshot.running = false;
                state->operation.reset();
            }
            state->condition.notify_all();
        }
        changed();
    });
    if (!started)
    {
        std::lock_guard lock(state->mutex);
        state->snapshot.running = false;
        state->snapshot.phase = Phase::Failed;
        state->snapshot.status = "provider.startFailed";
        state->snapshot.terminal = true;
        state->operation.reset();
        state->condition.notify_all();
    }
    return started;
}
void AttemptRunner::Cancel(const std::string &reason)
{
    std::function<void()> changed;
    {
        std::lock_guard lock(state_->mutex);
        if (state_->snapshot.phase == Phase::Submitted || state_->snapshot.terminal)
            return;
        if (state_->operation)
            state_->operation->cancelled = true;
        state_->result.reset();
        state_->snapshot.phase = Phase::Cancelled;
        state_->snapshot.status = reason;
        state_->snapshot.terminal = true;
        state_->condition.notify_all();
        changed = state_->changed;
    }
    if (changed)
        changed();
}
void AttemptRunner::Complete(bool accepted, const std::string &failure)
{
    std::function<void()> changed;
    {
        std::lock_guard lock(state_->mutex);
        if (state_->snapshot.terminal)
            return;
        if (state_->operation)
            state_->operation->cancelled = true;
        state_->result.reset();
        state_->condition.notify_all();
        state_->snapshot.phase = accepted ? Phase::Completed : Phase::Failed;
        state_->snapshot.status = accepted ? "provider.completed" : failure;
        state_->snapshot.terminal = true;
        changed = state_->changed;
    }
    if (changed)
        changed();
}
void AttemptRunner::ResetCompleted()
{
    std::lock_guard lock(state_->mutex);
    if (!state_->snapshot.running &&
        (state_->snapshot.phase == Phase::Completed || state_->snapshot.phase == Phase::Cancelled))
    {
        state_->snapshot.phase = Phase::Waiting;
        state_->snapshot.status = "provider.waiting";
        state_->snapshot.terminal = false;
    }
}
AttemptSnapshot AttemptRunner::Snapshot() const
{
    std::lock_guard lock(state_->mutex);
    return state_->snapshot;
}
std::optional<CredentialData> AttemptRunner::Consume()
{
    std::lock_guard lock(state_->mutex);
    if (state_->snapshot.phase != Phase::Ready || !state_->result)
        return {};
    if (std::chrono::steady_clock::now() >= state_->expiry)
    {
        state_->result.reset();
        state_->snapshot.phase = Phase::Failed;
        state_->snapshot.status = "provider.expired";
        state_->snapshot.terminal = true;
        state_->condition.notify_all();
        return {};
    }
    auto result = std::move(state_->result);
    state_->result.reset();
    state_->snapshot.phase = Phase::Submitted;
    state_->snapshot.status = "provider.submitted";
    state_->condition.notify_all();
    return result;
}
bool AttemptRunner::WaitIdle(DWORD ms) const
{
    std::unique_lock lock(state_->mutex);
    return state_->condition.wait_for(lock, std::chrono::milliseconds(ms),
                                      [&] { return !state_->snapshot.running; });
}
CredentialData AuthenticateWithBroker(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario, const UserMap &users,
                                      std::atomic_bool &cancel, const ProgressCallback &progress,
                                      AuthenticationStartTiming timing)
{
    constexpr GUID localProvider{
        0xA198529B, 0x730F, 0x4089, {0xB6, 0x46, 0xA1, 0x25, 0x57, 0xF5, 0x66, 0x5E}};
    static std::atomic_uint64_t sequence = 0;
    CredentialData data;
    data.taskStartedAt = timing.taskStartedAt;
    if (cancel)
        throw std::runtime_error("auth.cancelled");
    const auto connectStarted = GetTickCount64();
    data.pipe = fl::Connect(fl::AuthPipe, fl::auth::ConnectMs);
    const auto connectedAt = GetTickCount64();
    if (cancel)
        throw std::runtime_error("auth.cancelled");
    data.request.type = Message::BeginAuthentication;
    data.request.request = data.request.attempt = ++sequence;
    DWORD session = 0;
    Check(ProcessIdToSessionId(GetCurrentProcessId(), &session), "ipc.session");
    data.request.session = session;
    Json begin{{"scenario", static_cast<int>(scenario)}};
    try
    {
        if (timing.taskStartedAt)
        {
            Json performance{{"automatic", timing.automatic}, {"taskStartedTick", timing.taskStartedAt},
                             {"taskToConnectMs", auth::Elapsed(timing.taskStartedAt, connectStarted)},
                             {"connectMs", auth::Elapsed(connectStarted, connectedAt)}};
            if (timing.selectedAt)
            {
                performance["selectedTick"] = timing.selectedAt;
                performance["selectedToTaskMs"] = auth::Elapsed(timing.selectedAt, timing.taskStartedAt);
            }
            begin["performance"] = std::move(performance);
        }
    }
    catch (...) {}
    SetBody(data.request, begin);
    const auto deadline = GetTickCount64() + fl::auth::ProviderReadMs;
    WriteEnvelope(data.pipe.get(), data.request, &cancel, fl::auth::TimeLeft(deadline, fl::auth::ConnectMs));
    for (;;)
    {
        auto response = ReadEnvelope(data.pipe.get(), &cancel, fl::auth::TimeLeft(deadline));
        if (response.attempt != data.request.attempt || response.request != data.request.request ||
            response.session != session)
            throw std::runtime_error("ipc.correlation");
        auto body = Body(response);
        if (response.type == Message::Progress)
        {
            progress(body.value("status", "vision.noFace"));
            Envelope ack = data.request;
            ack.type = Message::Progress;
            SetBody(ack, Json::object());
            WriteEnvelope(data.pipe.get(), ack, &cancel,
                          fl::auth::TimeLeft(deadline, fl::auth::ProgressAckMs));
            continue;
        }
        if (response.type == Message::AttemptFailed)
        {
            AcknowledgeTerminal(data.pipe.get(), data.request, cancel);
            throw std::runtime_error(body.value("code", body.value("error", "auth.failed")));
        }
        if (response.type != Message::AuthenticationResult || !body.value("ok", false))
        {
            // Compatibility with a broker that still reports failure as an
            // AuthenticationResult(ok=false). Acknowledge it when possible, but
            // keep the original failure text as the source of truth.
            AcknowledgeTerminal(data.pipe.get(), data.request, cancel);
            throw std::runtime_error(body.value("error", "auth.failed"));
        }
        data.identity = body.at("identity").get<Identity>();
        if (auto found = users.find(data.identity.sid); found != users.end())
        {
            wchar_t guid[40]{};
            StringFromGUID2(found->second.first, guid, 40);
            data.identity.provider = Utf8(guid);
            const auto &qualified = found->second.second;
            auto split = qualified.find('\\');
            if (qualified.starts_with("MicrosoftAccount\\"))
            {
                data.identity.kind = AccountKind::MicrosoftAccount;
                data.identity.qualified = qualified;
            }
            else if (qualified.starts_with("AzureAD\\"))
                data.identity.kind = AccountKind::Entra;
            else if (found->second.first == localProvider && split != std::string::npos)
            {
                wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
                DWORD size = ARRAYSIZE(computer);
                Check(GetComputerNameW(computer, &size), "identity.computer");
                data.identity.domain = qualified.substr(0, split);
                data.identity.username = qualified.substr(split + 1);
                data.identity.qualified = qualified;
                data.identity.kind = Classify(data.identity.domain, Utf8(computer));
            }
        }
        auto encrypted = body.at("credential").get<std::vector<BYTE>>();
        auto bytes = UnprotectBytes(encrypted);
        if (bytes.size() < 2 || bytes.size() % 2 || bytes[bytes.size() - 1] || bytes[bytes.size() - 2])
        {
            Wipe(bytes);
            throw std::runtime_error("credential.invalid");
        }
        try
        {
            data.password = Secret(
                std::wstring_view(reinterpret_cast<const wchar_t *>(bytes.data()), bytes.size() / 2 - 1));
        }
        catch (...)
        {
            Wipe(bytes);
            throw;
        }
        Wipe(bytes);
        if (cancel)
            throw std::runtime_error("auth.cancelled");
        return data;
    }
}
} // namespace fl::provider
