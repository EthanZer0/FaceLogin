#pragma once
#include "fl/protocol.hpp"
namespace fl::auth
{
// Diagnostic inputs deliberately exclude identity strings and credential data.
struct SessionTraceContext
{
    uint64_t request, attempt;
    DWORD session;
    uint64_t expectedEpoch;
    int scenario;
    ULONGLONG started;
};
inline Json SessionTrace(const SessionTraceContext &context, const char *stage, const char *reason,
                         uint64_t observedEpoch, DWORD activeSession, ULONGLONG now)
{
    return {{"request", context.request}, {"attempt", context.attempt}, {"session", context.session},
            {"pid", GetCurrentProcessId()}, {"scenario", context.scenario}, {"stage", stage},
            {"reason", reason}, {"expectedEpoch", context.expectedEpoch}, {"observedEpoch", observedEpoch},
            {"activeSession", activeSession}, {"epochScope", "authentication"}, {"startedTick", context.started},
            {"elapsedMs", now >= context.started ? now - context.started : 0}};
}
} // namespace fl::auth
