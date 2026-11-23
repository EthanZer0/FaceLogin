#pragma once
#include "identity.hpp"
#include <credentialprovider.h>
#include "protocol.hpp"
#include <functional>
#include <memory>
#include <optional>

namespace fl::provider
{
enum class Phase
{
    Waiting,
    Recognizing,
    Ready,
    Submitted,
    Failed,
    Cancelled,
    Completed
};
struct AttemptSnapshot
{
    uint64_t id = 0;
    Phase phase = Phase::Waiting;
    std::string status = "provider.waiting";
    bool running = false;
    // Set once a failure/cancellation/completion has been recorded. Progress
    // callbacks are advisory and may never overwrite a terminal outcome.
    bool terminal = false;
};
struct CredentialData
{
    Identity identity;
    Secret password;
    Handle pipe;
    Envelope request;
    ULONGLONG taskStartedAt = 0, readyAt = 0, notifyAt = 0, serializeAt = 0, returnedAt = 0;
};
struct AuthenticationStartTiming
{
    ULONGLONG selectedAt = 0, taskStartedAt = 0;
    bool automatic = false;
};
using ProgressCallback = std::function<void(const std::string &)>;
using AuthenticationBackend = std::function<CredentialData(std::atomic_bool &, const ProgressCallback &)>;
class AttemptRunner
{
    struct State;
    std::shared_ptr<State> state_;

  public:
    explicit AttemptRunner(std::function<void()> changed);
    ~AttemptRunner();
    bool Start(AuthenticationBackend backend, std::shared_ptr<void> lifetime, uint32_t readyTtl = 5000);
    void Cancel(const std::string &reason = "provider.cancelled");
    void Complete(bool accepted, const std::string &failure = "credential.rejected");
    void ResetCompleted();
    AttemptSnapshot Snapshot() const;
    std::optional<CredentialData> Consume();
    bool WaitIdle(DWORD milliseconds) const;
};
using UserMap = std::map<std::string, std::pair<GUID, std::string>>;
CredentialData AuthenticateWithBroker(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario, const UserMap &users,
                                      std::atomic_bool &cancel, const ProgressCallback &progress,
                                      AuthenticationStartTiming timing = {});
} // namespace fl::provider
