#pragma once
#include <string>
#include <string_view>
namespace fl::auth
{
inline std::string FailureKey(std::string_view status)
{
    return std::string(status.substr(0, status.find_first_of(":;")));
}
// Keep transport/service failures distinct from a real recognition deadline.
// The UI may localize every kind, but it must never turn a broken auth pipe
// into "recognition timed out".
inline std::string FailureKind(std::string_view status)
{
    const auto key = FailureKey(status);
    if (key.starts_with("liveness."))
        return "liveness";
    if (key == "vision.timeout")
        return "timeout";
    if (key.starts_with("ipc."))
        return "transport";
    if (key.starts_with("camera."))
        return "camera";
    if (key.starts_with("model."))
        return "model";
    if (key.starts_with("identity.") || key.starts_with("credential.") || key.starts_with("account.") ||
        key == "auth.sessionOwner")
        return "account";
    if (key.starts_with("store."))
        return "storage";
    if (key.starts_with("auth."))
        return "auth";
    return "internal";
}
} // namespace fl::auth
