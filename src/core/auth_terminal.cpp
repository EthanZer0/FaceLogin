#include "fl/auth_terminal.hpp"
namespace fl::auth
{
TerminalDelivery DeliverFailure(HANDLE pipe, const Envelope &request, std::string_view code,
                                std::atomic_bool *stop, DWORD ackTimeout)
{
    TerminalDelivery delivery;
    const auto key = FailureKey(code);
    const auto deadline = GetTickCount64() + ackTimeout;
    try
    {
        Envelope failure = request;
        failure.type = Message::AttemptFailed;
        SetBody(failure, {{"ok", false}, {"kind", FailureKind(key)}, {"code", key}});
        WriteEnvelope(pipe, failure, stop, ackTimeout);
        delivery.written = true;
        auto receipt = ReadEnvelope(pipe, stop, auth::TimeLeft(deadline));
        delivery.acknowledged = receipt.type == Message::AttemptResultAck &&
                                 receipt.request == request.request && receipt.attempt == request.attempt &&
                                 receipt.session == request.session;
        if (!delivery.acknowledged)
            delivery.error = "ipc.correlation";
    }
    catch (const std::exception &error)
    {
        delivery.error = error.what();
    }
    return delivery;
}
} // namespace fl::auth
