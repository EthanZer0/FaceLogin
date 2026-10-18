#include "fl/protocol.hpp"
#include "fl/identity.hpp"
#include <sddl.h>
#include <wtsapi32.h>
namespace fl
{
namespace
{
void Transfer(HANDLE h, BYTE *bytes, DWORD n, bool write, std::atomic_bool *stop, DWORD timeout)
{
    ULONGLONG deadline = GetTickCount64() + timeout;
    DWORD done = 0;
    while (done < n)
    {
        if (stop && stop->load())
            throw std::runtime_error("auth.cancelled");
        Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        Check(static_cast<bool>(event), "ipc.event");
        OVERLAPPED ov{};
        ov.hEvent = event.get();
        DWORD count = 0;
        BOOL ok = write ? WriteFile(h, bytes + done, n - done, &count, &ov)
                        : ReadFile(h, bytes + done, n - done, &count, &ov);
        if (!ok)
        {
            Check(GetLastError() == ERROR_IO_PENDING, "ipc.transfer");
            for (;;)
            {
                DWORD wait = WaitForSingleObject(event.get(), 25);
                if (wait == WAIT_OBJECT_0)
                    break;
                if (wait != WAIT_TIMEOUT || (stop && stop->load()) || GetTickCount64() >= deadline)
                {
                    CancelIoEx(h, &ov);
                    WaitForSingleObject(event.get(), INFINITE);
                    throw std::runtime_error("ipc.timeout");
                }
            }
            Check(GetOverlappedResult(h, &ov, &count, FALSE), "ipc.result");
        }
        if (!count)
            throw std::runtime_error("ipc.disconnected");
        done += count;
    }
}
} // namespace
Envelope ReadEnvelope(HANDLE h, std::atomic_bool *stop, DWORD timeout)
{
    std::vector<BYTE> b(32);
    Transfer(h, b.data(), 32, false, stop, timeout);
    uint32_t n = 0;
    memcpy(&n, b.data() + 8, 4);
    if (n > MaxPayload)
        throw std::runtime_error("ipc.tooLarge");
    b.resize(32ull + n);
    if (n)
        Transfer(h, b.data() + 32, n, false, stop, timeout);
    auto e = Decode(b);
    Wipe(b);
    return e;
}
void WriteEnvelope(HANDLE h, const Envelope &e, std::atomic_bool *stop, DWORD timeout)
{
    auto b = Encode(e);
    try
    {
        Transfer(h, b.data(), static_cast<DWORD>(b.size()), true, stop, timeout);
    }
    catch (...)
    {
        Wipe(b);
        throw;
    }
    Wipe(b);
}
Handle Connect(const wchar_t *pipe, DWORD timeout)
{
    ULONGLONG end = GetTickCount64() + timeout;
    for (;;)
    {
        Handle h(CreateFileW(pipe, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                             nullptr));
        if (h)
        {
            ULONG pid = 0;
            Check(GetNamedPipeServerProcessId(h.get(), &pid), "ipc.server");
            Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            HANDLE raw = nullptr;
            Check(process && OpenProcessToken(process.get(), TOKEN_QUERY, &raw), "ipc.serverToken");
            Handle token(raw);
            if (!IsSystem(token.get()))
                throw std::runtime_error("ipc.untrustedServer");
            return h;
        }
        if (GetTickCount64() >= end)
            throw std::runtime_error("service.unavailable");
        WaitNamedPipeW(pipe, 100);
    }
}
Peer InspectPeer(HANDLE pipe)
{
    Peer p;
    Check(GetNamedPipeClientProcessId(pipe, &p.pid), "ipc.peerPid");
    Check(ImpersonateNamedPipeClient(pipe), "ipc.impersonate");
    HANDLE raw = nullptr;
    BOOL ok = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &raw);
    RevertToSelf();
    Check(ok, "ipc.peerToken");
    p.token.reset(raw);
    p.sid = TokenSid(raw);
    p.system = IsSystem(raw);
    p.admin = IsAdmin(raw);
    DWORD n = 0;
    Check(GetTokenInformation(raw, TokenSessionId, &p.session, sizeof(p.session), &n), "ipc.peerSession");
    if (p.session != 0)
    {
        LPWSTR protocol = nullptr;
        DWORD size = 0;
        Check(WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, p.session, WTSClientProtocolType,
                                          &protocol, &size),
              "ipc.sessionProtocol");
        bool local = size >= sizeof(USHORT) && *reinterpret_cast<USHORT *>(protocol) == 0;
        WTSFreeMemory(protocol);
        if (!local)
            throw std::runtime_error("identity.unsupported");
    }
    return p;
}
void Authorize(const Peer &p, bool auth, Message type, uint32_t session)
{
    if (session != p.session)
        throw std::runtime_error("ipc.session");
    if (auth)
    {
        if (!p.system || (type != Message::BeginAuthentication && type != Message::SubmissionResult &&
                          type != Message::CancelAuthentication && type != Message::ClaimAutomaticAttempt))
            throw std::runtime_error("ipc.denied");
    }
    else
    {
        if (type == Message::BeginAuthentication || type == Message::AuthenticationResult ||
            type == Message::SubmissionResult || type == Message::CancelAuthentication ||
            type == Message::Progress || type == Message::ClaimAutomaticAttempt)
            throw std::runtime_error("ipc.denied");
        if ((type == Message::Settings || type == Message::ActivateModel) && !p.admin)
            throw std::runtime_error("ipc.adminRequired");
    }
}
Handle Listen(const wchar_t *name, bool auth, std::atomic_bool &stop)
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    Check(ConvertStringSecurityDescriptorToSecurityDescriptorW(
              auth ? L"D:P(A;;GA;;;SY)" : L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)", SDDL_REVISION_1, &sd,
              nullptr),
          "ipc.acl");
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    Handle pipe(CreateNamedPipeW(name,
                                 PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                 PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                 1, 65536, 65536, 30000, &sa));
    LocalFree(sd);
    Check(static_cast<bool>(pipe), "ipc.listen");
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    OVERLAPPED ov{};
    ov.hEvent = event.get();
    if (!ConnectNamedPipe(pipe.get(), &ov))
    {
        DWORD error = GetLastError();
        if (error != ERROR_PIPE_CONNECTED)
        {
            Check(error == ERROR_IO_PENDING, "ipc.connect");
            while (WaitForSingleObject(event.get(), 50) == WAIT_TIMEOUT)
            {
                if (stop.load())
                {
                    CancelIoEx(pipe.get(), &ov);
                    WaitForSingleObject(event.get(), INFINITE);
                    throw std::runtime_error("service.stopping");
                }
            }
            DWORD n = 0;
            Check(GetOverlappedResult(pipe.get(), &ov, &n, FALSE), "ipc.accept");
        }
    }
    return pipe;
}
Envelope Call(Message type, const Json &body, uint64_t attempt, DWORD timeout)
{
    auto h = Connect(type == Message::BeginAuthentication || type == Message::SubmissionResult ||
                             type == Message::CancelAuthentication || type == Message::ClaimAutomaticAttempt
                         ? AuthPipe
                         : ManagementPipe,
                     std::min<DWORD>(timeout, 3000));
    Envelope e;
    e.type = type;
    e.request = GetTickCount64();
    e.attempt = attempt;
    DWORD session = 0;
    Check(ProcessIdToSessionId(GetCurrentProcessId(), &session), "ipc.session");
    e.session = session;
    SetBody(e, body);
    WriteEnvelope(h.get(), e);
    auto response = ReadEnvelope(h.get(), nullptr, timeout);
    if (response.request != e.request || response.attempt != e.attempt || response.session != e.session)
        throw std::runtime_error("ipc.correlation");
    if (type != Message::BeginAuthentication && type != Message::SubmissionResult &&
        type != Message::CancelAuthentication)
    {
        Envelope ack = e;
        ack.type = Message::Progress;
        SetBody(ack, Json::object());
        WriteEnvelope(h.get(), ack);
    }
    return response;
}
} // namespace fl
