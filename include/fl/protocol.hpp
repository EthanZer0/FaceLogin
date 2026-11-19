#pragma once
#include "base.hpp"
#include <atomic>
namespace fl
{
enum class Message : uint16_t
{
    Health = 1,
    ListFaces,
    BeginEnrollment,
    CommitEnrollment,
    DeleteFace,
    Settings,
    ActivateModel,
    BeginAuthentication,
    CancelAuthentication,
    Progress,
    AuthenticationResult,
    SubmissionResult,
    UpdatePassword,
    Diagnostics,
    ClaimAutomaticAttempt,
    StartPreview,
    EnrollmentStatus,
    CaptureEnrollment,
    CancelEnrollment,
    RenameFace,
    ListCameras,
    // Broker -> provider: terminal failure. This is separate from
    // AuthenticationResult, which now only carries a successful credential.
    AttemptFailed,
    // Provider -> broker: receipt for a terminal failure. The broker waits for
    // this frame before disconnecting the auth pipe.
    AttemptResultAck,
    DiagnosticsSnapshot,
    ModelCatalog,
    Last
};
struct Envelope
{
    Message type = Message::Health;
    uint64_t request = 0, attempt = 0;
    uint32_t session = 0;
    std::vector<BYTE> payload;
    ~Envelope()
    {
        Wipe(payload);
    }
};
constexpr uint32_t MaxPayload = 1024 * 1024;
std::vector<BYTE> Encode(const Envelope &);
Envelope Decode(std::span<const BYTE>);
enum class AuthState
{
    Idle,
    Preparing,
    Capturing,
    Verifying,
    ReadyToSubmit,
    Submitted,
    Completed,
    Failed,
    Cancelled,
    TimedOut
};
class Attempt
{
    uint64_t id_ = 0;
    uint32_t session_ = 0;
    AuthState state_ = AuthState::Idle;

  public:
    void Begin(uint64_t id, uint32_t session);
    bool Transition(uint64_t id, uint32_t session, AuthState next);
    AuthState state() const
    {
        return state_;
    }
    uint64_t id() const
    {
        return id_;
    }
};
Json Body(const Envelope &);
Json PreviewPresentation(const Json &);
Json TrackingPresentation(const Json &);
void SetBody(Envelope &, const Json &);
inline bool IsTerminalMessage(Message type)
{
    return type == Message::AuthenticationResult || type == Message::AttemptFailed;
}
Envelope ReadEnvelope(HANDLE, std::atomic_bool *stop = nullptr, DWORD timeout = 30000);
void WriteEnvelope(HANDLE, const Envelope &, std::atomic_bool *stop = nullptr, DWORD timeout = 30000);
Handle Connect(const wchar_t *pipe, DWORD timeout = 3000);
struct Peer
{
    Handle token;
    DWORD pid = 0, session = 0;
    std::string sid;
    bool system = false, admin = false;
};
Peer InspectPeer(HANDLE pipe);
void Authorize(const Peer &, bool auth, Message, uint32_t session);
Envelope Call(Message, const Json &, uint64_t attempt = 0, DWORD timeout = 30000);
Handle CreateListener(const wchar_t *, bool auth, bool first, DWORD instances);
void AcceptListener(HANDLE, std::atomic_bool &stop);
} // namespace fl
