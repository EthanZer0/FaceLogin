#pragma once
#include "base.hpp"

namespace fl::console
{
inline constexpr wchar_t RecoveryParameters[] = L"recover";
inline bool ConfirmedRecovery(const Json &body)
{
    return body.is_object() && body.contains("confirmed") && body["confirmed"].is_boolean() &&
           body["confirmed"].get<bool>();
}
inline const char *RecoveryError(bool launched, DWORD launchError, DWORD waitResult, DWORD exitCode)
{
    if (!launched) return launchError == ERROR_CANCELLED ? "recovery.cancelled" : "recovery.failed";
    if (waitResult == WAIT_TIMEOUT) return "recovery.timeout";
    if (waitResult != WAIT_OBJECT_0 || exitCode != 0) return "recovery.failed";
    return nullptr;
}
}
