#include "fl/auth_terminal.hpp"
#include "fl/auth_session.hpp"
#include "fl/auth_diagnostics.hpp"
#include "fl/session_epochs.hpp"
#include "fl/protocol.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <exception>
#include <thread>
using namespace fl;
TEST(SessionEpochs, LockDuringEarlyAuthenticationOnlyEndsEnrollment)
{
    SessionEpochs epochs;
    epochs.Observe(WTS_SESSION_LOGON);
    const auto authentication = epochs.For(SessionScope::Authentication);
    const auto enrollment = epochs.For(SessionScope::Enrollment);
    epochs.Observe(WTS_SESSION_LOCK);
    EXPECT_EQ(epochs.For(SessionScope::Authentication), authentication);
    EXPECT_NE(epochs.For(SessionScope::Enrollment), enrollment);
    epochs.Observe(WTS_SESSION_LOCK);
    EXPECT_EQ(epochs.For(SessionScope::Authentication), authentication);
}
TEST(SessionEpochs, UnlockRelockInvalidatesOldAttemptInSameWindowsSession)
{
    SessionEpochs epochs;
    epochs.Observe(WTS_SESSION_LOCK);
    const auto oldAttempt = epochs.authentication;
    epochs.Observe(WTS_SESSION_UNLOCK);
    EXPECT_NE(epochs.authentication, oldAttempt);
    const auto newAttempt = epochs.authentication;
    epochs.Observe(WTS_SESSION_LOCK);
    EXPECT_EQ(epochs.authentication, newAttempt);
    EXPECT_NE(epochs.authentication, oldAttempt);
}
TEST(SessionEpochs, LogoutAndDisconnectEndBothScopes)
{
    for (DWORD event : {WTS_SESSION_LOGOFF, WTS_CONSOLE_DISCONNECT, WTS_REMOTE_DISCONNECT})
    {
        SessionEpochs epochs;
        const auto previous = epochs;
        epochs.Observe(event);
        EXPECT_NE(epochs.enrollment, previous.enrollment) << event;
        EXPECT_NE(epochs.authentication, previous.authentication) << event;
        EXPECT_TRUE(SessionEpochs::EndsEnrollment(event));
    }
}
TEST(SessionEpochs, ArrivalAndReadinessNotificationsDoNotInvalidateAuthentication)
{
    SessionEpochs epochs;
    epochs.Observe(WTS_SESSION_LOCK);
    const auto previous = epochs;
    for (DWORD event : {WTS_SESSION_LOGON, WTS_CONSOLE_CONNECT, WTS_REMOTE_CONNECT, WTS_SESSION_REMOTE_CONTROL})
        epochs.Observe(event);
    EXPECT_EQ(epochs.authentication, previous.authentication);
    EXPECT_EQ(epochs.enrollment, previous.enrollment);
}
TEST(SessionEpochs, OtherSessionCannotInvalidateBoundSession)
{
    std::map<DWORD, SessionEpochs> sessions;
    const auto bound = sessions[6];
    sessions[7].Observe(WTS_SESSION_LOGOFF);
    EXPECT_EQ(sessions[6].authentication, bound.authentication);
    EXPECT_EQ(sessions[6].enrollment, bound.enrollment);
}
TEST(AuthSessionDiagnostics, KeepsCorrelationEpochsAndElapsedTime)
{
    const auth::SessionTraceContext context{21, 7, 3, 4, CPUS_UNLOCK_WORKSTATION, 100};
    const auto trace = auth::SessionTrace(context, "afterFrame", "epochChanged", 5, 3, 142);
    EXPECT_EQ(trace.at("request"), 21);
    EXPECT_EQ(trace.at("attempt"), 7);
    EXPECT_EQ(trace.at("session"), 3);
    EXPECT_EQ(trace.at("expectedEpoch"), 4);
    EXPECT_EQ(trace.at("observedEpoch"), 5);
    EXPECT_EQ(trace.at("elapsedMs"), 42);
    EXPECT_EQ(trace.at("reason"), "epochChanged");
    EXPECT_EQ(trace.at("stage"), "afterFrame");
}
TEST(AuthSessionDiagnostics, ContainsOnlyExplicitDiagnosticFields)
{
    const auto trace = auth::SessionTrace({1, 2, 3, 4, CPUS_LOGON, 100}, "bind", "begin", 4, 3, 100);
    std::vector<std::string> keys;
    for (auto it = trace.begin(); it != trace.end(); ++it) keys.push_back(it.key());
    EXPECT_EQ(keys, (std::vector<std::string>{"activeSession", "attempt", "elapsedMs", "epochScope", "expectedEpoch",
        "observedEpoch", "pid", "reason", "request", "scenario", "session", "stage", "startedTick"}));
}
TEST(AuthSessionDiagnostics, DoesNotUnderflowElapsedTime)
{
    const auto trace = auth::SessionTrace({1, 2, 3, 4, CPUS_LOGON, 100}, "bind", "begin", 4, 3, 99);
    EXPECT_EQ(trace.at("elapsedMs"), 0);
}
namespace
{
std::wstring PipeName()
{
    return L"\\\\.\\pipe\\FaceLogin3.AuthProtocol." + std::to_wstring(GetCurrentProcessId()) + L"." +
           std::to_wstring(GetTickCount64());
}
Handle OpenServer(const std::wstring &name)
{
    return Handle(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                                   PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0,
                                   nullptr));
}
Handle OpenClient(const std::wstring &name)
{
    return Handle(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED, nullptr));
}
void ConnectServer(HANDLE pipe)
{
    OVERLAPPED connect{};
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    ASSERT_TRUE(event);
    connect.hEvent = event.get();
    if (ConnectNamedPipe(pipe, &connect))
        return;
    const DWORD error = GetLastError();
    if (error == ERROR_PIPE_CONNECTED)
        return;
    ASSERT_EQ(error, ERROR_IO_PENDING);
    ASSERT_EQ(WaitForSingleObject(event.get(), 3000), WAIT_OBJECT_0);
    DWORD bytes = 0;
    ASSERT_TRUE(GetOverlappedResult(pipe, &connect, &bytes, FALSE));
}
} // namespace
TEST(AuthProtocol, TerminalFailureIsAcknowledgedBeforeThePipeIsClosed)
{
    const auto name = PipeName();
    auto server = OpenServer(name);
    ASSERT_TRUE(server);

    std::atomic_bool clientOk = false;
    std::exception_ptr clientError;
    std::thread client([&] {
        try
        {
            auto pipe = OpenClient(name);
            ASSERT_TRUE(pipe);
            // Simulate LogonUI being momentarily descheduled before reading the
            // terminal frame. The broker must still wait for the receipt.
            Sleep(100);
            auto failure = ReadEnvelope(pipe.get(), nullptr, 3000);
            EXPECT_EQ(failure.type, Message::AttemptFailed);
            EXPECT_EQ(failure.attempt, 41u);
            EXPECT_FALSE(Body(failure).value("ok", true));
            EXPECT_EQ(Body(failure).value("code", ""), "liveness.antispoofFailed");
            Envelope ack = failure;
            ack.type = Message::AttemptResultAck;
            SetBody(ack, Json::object());
            WriteEnvelope(pipe.get(), ack, nullptr, 3000);
            clientOk = true;
        }
        catch (...)
        {
            clientError = std::current_exception();
        }
    });

    ConnectServer(server.get());
    Envelope request;
    request.type = Message::BeginAuthentication;
    request.request = 40;
    request.attempt = 41;
    request.session = 2;
    SetBody(request, {{"scenario", 0}});
    auto delivery = auth::DeliverFailure(server.get(), request, "liveness.antispoofFailed", nullptr, 3000);
    EXPECT_TRUE(delivery.written);
    EXPECT_TRUE(delivery.acknowledged);
    client.join();
    if (clientError)
        std::rethrow_exception(clientError);
    EXPECT_TRUE(clientOk);
}
TEST(AuthProtocol, MissingTerminalAckIsNotTreatedAsSuccess)
{
    const auto name = PipeName();
    auto server = OpenServer(name);
    ASSERT_TRUE(server);

    std::atomic_bool clientRead = false;
    std::thread client([&] {
        auto pipe = OpenClient(name);
        ASSERT_TRUE(pipe);
        auto failure = ReadEnvelope(pipe.get(), nullptr, 3000);
        EXPECT_EQ(failure.type, Message::AttemptFailed);
        clientRead = true;
        // Deliberately do not send AttemptResultAck.
    });

    ConnectServer(server.get());
    Envelope request;
    request.type = Message::BeginAuthentication;
    request.request = 50;
    request.attempt = 51;
    request.session = 2;
    SetBody(request, {{"scenario", 0}});
    auto delivery = auth::DeliverFailure(server.get(), request, "vision.timeout", nullptr, 500);
    EXPECT_TRUE(delivery.written);
    EXPECT_FALSE(delivery.acknowledged);
    client.join();
    EXPECT_TRUE(clientRead);
}
TEST(AuthProtocol, CredentialsStayBoundToTheOwnerEvenInTheCombinedLogonScenario)
{
    EXPECT_THROW(auth::ValidateScenario(CPUS_CREDUI), std::runtime_error);
    EXPECT_THROW(auth::BoundOwner(CPUS_UNLOCK_WORKSTATION, {}), std::runtime_error);
    EXPECT_EQ(auth::BoundOwner(CPUS_LOGON, "owner-sid"), "owner-sid");
    EXPECT_EQ(auth::BoundOwner(CPUS_UNLOCK_WORKSTATION, "owner-sid"), "owner-sid");
    EXPECT_TRUE(auth::BoundOwner(CPUS_LOGON, {}).empty());
}
TEST(AuthProtocol, StartupAndProgressShareTheRemainingAttemptBudget)
{
    const ULONGLONG deadline = 1000 + auth::TotalMs;
    EXPECT_EQ(auth::Remaining(deadline, 1000, auth::ProgressAckMs), auth::ProgressAckMs);
    EXPECT_EQ(auth::Remaining(deadline, deadline - 75, auth::ProgressAckMs), 75u);
    EXPECT_EQ(auth::Remaining(deadline, deadline, auth::TerminalAckMs), 0u);
    EXPECT_EQ(auth::Remaining(deadline, deadline + 1, auth::TerminalAckMs), 0u);
}
TEST(AuthProtocol, AccountAndStoreErrorsRemainDistinct)
{
    EXPECT_EQ(auth::FailureKind("auth.sessionOwner"), "account");
    EXPECT_EQ(auth::FailureKind("account.missing"), "account");
    EXPECT_EQ(auth::FailureKind("store.crypto: 13"), "storage");
    EXPECT_EQ(auth::FailureKind("ipc.timeout"), "transport");
}
TEST(AuthProtocol, ManagementListenersCarryIndependentAuthorizedRequests)
{
    const auto name = PipeName();
    std::atomic_bool stop = false;
    auto first = CreateListener(name.c_str(), false, true, 2);
    const auto open = [&] {
        return Handle(CreateFileW(name.c_str(), FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES |
                                 SYNCHRONIZE, 0, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
    };
    auto client1 = open();
    ASSERT_TRUE(client1);
    AcceptListener(first.get(), stop);
    auto second = CreateListener(name.c_str(), false, false, 2);
    auto client2 = open();
    ASSERT_TRUE(client2);
    AcceptListener(second.get(), stop);
    Envelope request;
    request.type = Message::Health;
    request.request = 17;
    WriteEnvelope(client2.get(), request, nullptr, 1000);
    EXPECT_EQ(ReadEnvelope(second.get(), nullptr, 1000).request, 17u);
    DisconnectNamedPipe(first.get());
    client1.reset();
    std::exception_ptr acceptError;
    std::jthread accept([&] {
        try
        {
            AcceptListener(first.get(), stop);
        }
        catch (...)
        {
            acceptError = std::current_exception();
        }
    });
    auto reconnected = open();
    if (!reconnected && WaitNamedPipeW(name.c_str(), 1000))
        reconnected = open();
    if (!reconnected)
        stop = true;
    accept.join();
    ASSERT_TRUE(reconnected);
    if (acceptError)
        std::rethrow_exception(acceptError);
    request.request = 18;
    WriteEnvelope(reconnected.get(), request, nullptr, 1000);
    EXPECT_EQ(ReadEnvelope(first.get(), nullptr, 1000).request, 18u);
}
