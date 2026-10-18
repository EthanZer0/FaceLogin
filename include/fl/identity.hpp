#pragma once
#include "base.hpp"
namespace fl
{
enum class AccountKind
{
    Unknown,
    Local,
    ActiveDirectory,
    MicrosoftAccount,
    Entra
};
struct Identity
{
    std::string sid, domain, username, qualified, upn, provider;
    AccountKind kind = AccountKind::Unknown;
    bool verified = false;
};
void to_json(Json &, const Identity &);
void from_json(const Json &, Identity &);
std::string TokenSid(HANDLE token);
Identity ResolveToken(HANDLE token);
Identity ResolveSid(const std::string &sid, const Identity *trustedCache = nullptr);
AccountKind Classify(const std::string &authority, const std::string &computer, bool msaEvidence = false);
void ValidatePassword(const Identity &, const Secret &);
bool IsSystem(HANDLE token);
bool IsAdmin(HANDLE token);
} // namespace fl
