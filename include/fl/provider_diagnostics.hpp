#pragma once
#include "provider_login.hpp"
namespace fl::provider
{
// Explicit fields only: never identity, account names, paths, password or embeddings.
inline Json LifecycleTrace(const LoginActivation &login, const AttemptSnapshot &attempt,
                           uint64_t activation, bool selected, bool advised, int scenario,
                           const char *event, const char *reason, uint64_t credential = 0)
{
    DWORD session = MAXDWORD;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return {{"event", event}, {"reason", reason}, {"pid", GetCurrentProcessId()}, {"credential", credential},
            {"session", session}, {"generation", login.generation}, {"entrySession", login.session},
            {"entry", login.entry}, {"armed", login.armed}, {"automaticAttempt", login.automaticAttempt},
            {"attempt", attempt.id}, {"phase", static_cast<int>(attempt.phase)},
            {"activation", activation}, {"selected", selected}, {"advised", advised},
            {"surfaceActive", login.UseSurface(selected)},
            {"scenario", scenario}, {"time", GetTickCount64()}};
}
void WriteLifecycleTrace(Json record) noexcept;
} // namespace fl::provider
