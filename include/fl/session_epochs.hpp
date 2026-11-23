#pragma once
#include <windows.h>
#include <cstdint>
namespace fl
{
enum class SessionScope { Enrollment, Authentication };
struct SessionEpochs
{
    uint64_t enrollment = 0, authentication = 0;
    static bool EndsEnrollment(DWORD event)
    {
        return event == WTS_SESSION_LOCK || event == WTS_SESSION_LOGOFF ||
               event == WTS_CONSOLE_DISCONNECT || event == WTS_REMOTE_DISCONNECT;
    }
    void Observe(DWORD event)
    {
        if (EndsEnrollment(event)) ++enrollment;
        // Locking enters the environment in which authentication is intended
        // to run. Unlocking ends it, even if the account/session ID stays equal.
        if (event == WTS_SESSION_UNLOCK ||
            event == WTS_SESSION_LOGOFF || event == WTS_CONSOLE_DISCONNECT ||
            event == WTS_REMOTE_DISCONNECT) ++authentication;
    }
    uint64_t For(SessionScope scope) const
    {
        return scope == SessionScope::Authentication ? authentication : enrollment;
    }
};
}
