#pragma once
#include "auth_budget.hpp"
#include "auth_failure.hpp"
#include "protocol.hpp"
#include <string>
#include <string_view>
namespace fl::auth
{
struct TerminalDelivery
{
    bool written = false;
    bool acknowledged = false;
    std::string error;
};
// Broker-side terminal failure delivery. The frame is written first, then the
// broker waits for AttemptResultAck. A disconnect is never treated as an
// implicit acknowledgement.
TerminalDelivery DeliverFailure(HANDLE pipe, const Envelope &request, std::string_view code,
                                std::atomic_bool *stop, DWORD ackTimeout = TerminalAckMs);
} // namespace fl::auth
