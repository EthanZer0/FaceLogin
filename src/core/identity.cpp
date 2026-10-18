#include "fl/identity.hpp"
#include <sddl.h>
namespace fl
{
void to_json(Json &j, const Identity &i)
{
    j = {{"sid", i.sid},
         {"domain", i.domain},
         {"username", i.username},
         {"qualified", i.qualified},
         {"upn", i.upn},
         {"provider", i.provider},
         {"kind", static_cast<int>(i.kind)},
         {"verified", i.verified}};
}
void from_json(const Json &j, Identity &i)
{
    i.sid = j.at("sid");
    i.domain = j.at("domain");
    i.username = j.at("username");
    i.qualified = j.at("qualified");
    i.upn = j.value("upn", "");
    i.provider = j.value("provider", "");
    int k = j.at("kind");
    if (k < 0 || k > 4)
        throw std::runtime_error("identity.kind");
    i.kind = static_cast<AccountKind>(k);
    i.verified = j.value("verified", false);
}
std::string TokenSid(HANDLE token)
{
    DWORD n = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &n);
    std::vector<BYTE> b(n);
    Check(n && GetTokenInformation(token, TokenUser, b.data(), n, &n), "token SID");
    LPWSTR text = nullptr;
    Check(ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(b.data())->User.Sid, &text), "SID text");
    std::string r = Utf8(text);
    LocalFree(text);
    return r;
}
bool IsSystem(HANDLE token)
{
    return TokenSid(token) == "S-1-5-18";
}
bool IsAdmin(HANDLE token)
{
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID sid = nullptr;
    Check(AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0,
                                   0, 0, &sid),
          "admin SID");
    BOOL member = FALSE;
    BOOL ok = CheckTokenMembership(token, sid, &member);
    FreeSid(sid);
    return ok && member;
}
AccountKind Classify(const std::string &authority, const std::string &computer, bool msaEvidence)
{
    if (_stricmp(authority.c_str(), "MicrosoftAccount") == 0)
        return AccountKind::MicrosoftAccount;
    if (_stricmp(authority.c_str(), "AzureAD") == 0)
        return AccountKind::Entra;
    if (authority.empty() || computer.empty())
        return AccountKind::Unknown;
    if (_stricmp(authority.c_str(), computer.c_str()) == 0)
        return msaEvidence ? AccountKind::MicrosoftAccount : AccountKind::Local;
    return AccountKind::ActiveDirectory;
}
Identity ResolveSid(const std::string &sidText, const Identity *cache)
{
    PSID sid = nullptr;
    Check(ConvertStringSidToSidW(Wide(sidText).c_str(), &sid), "parse SID");
    DWORD n = 0, d = 0;
    SID_NAME_USE use{};
    LookupAccountSidW(nullptr, sid, nullptr, &n, nullptr, &d, &use);
    std::vector<wchar_t> name(n), domain(d ? d : 1);
    BOOL ok = n && LookupAccountSidW(nullptr, sid, name.data(), &n, domain.data(), &d, &use);
    LocalFree(sid);
    if (!ok)
    {
        if (cache && cache->verified && cache->sid == sidText && cache->kind != AccountKind::Unknown &&
            !cache->domain.empty() && !cache->username.empty())
            return *cache;
        throw std::runtime_error("identity.unresolved");
    }
    if (use != SidTypeUser)
        throw std::runtime_error("identity.notUser");
    wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD c = ARRAYSIZE(computer);
    Check(GetComputerNameW(computer, &c), "computer name");
    Identity i;
    i.sid = sidText;
    i.domain = Utf8(domain.data());
    i.username = Utf8(name.data());
    i.kind = Classify(i.domain, Utf8(computer));
    i.qualified = i.domain + "\\" + i.username;
    i.verified = true;
    if (cache && cache->verified && cache->sid == sidText && cache->kind == AccountKind::MicrosoftAccount &&
        i.kind == AccountKind::Local)
    {
        i = *cache;
    }
    return i;
}
Identity ResolveToken(HANDLE token)
{
    Identity i = ResolveSid(TokenSid(token));
    // A secondary linked personal account cannot replace the primary AD/Entra identity.
    if (i.kind == AccountKind::ActiveDirectory || i.kind == AccountKind::Entra)
        return i;
    DWORD n = 0;
    GetTokenInformation(token, TokenGroups, nullptr, 0, &n);
    std::vector<BYTE> b(n);
    Check(n && GetTokenInformation(token, TokenGroups, b.data(), n, &n), "token groups");
    auto *g = reinterpret_cast<TOKEN_GROUPS *>(b.data());
    for (DWORD k = 0; k < g->GroupCount; k++)
    {
        PSID s = g->Groups[k].Sid;
        LPWSTR text = nullptr;
        if (!ConvertSidToStringSidW(s, &text))
            continue;
        bool msa = std::wstring_view(text).starts_with(L"S-1-11-96-");
        LocalFree(text);
        if (!msa)
            continue;
        DWORD a = 0, d = 0;
        SID_NAME_USE use{};
        LookupAccountSidW(nullptr, s, nullptr, &a, nullptr, &d, &use);
        std::vector<wchar_t> name(a), domain(d ? d : 1);
        if (a && LookupAccountSidW(nullptr, s, name.data(), &a, domain.data(), &d, &use) &&
            _wcsicmp(domain.data(), L"MicrosoftAccount") == 0)
        {
            i.kind = AccountKind::MicrosoftAccount;
            i.upn = Utf8(name.data());
            i.domain = "MicrosoftAccount";
            i.username = i.upn;
            i.qualified = i.domain + "\\" + i.upn;
            break;
        }
    }
    if (i.kind == AccountKind::MicrosoftAccount && i.upn.empty())
        i.upn = i.username;
    return i;
}
void ValidatePassword(const Identity &i, const Secret &password)
{
    if (!i.verified || i.kind == AccountKind::Unknown || i.kind == AccountKind::Entra)
        throw std::runtime_error("identity.unsupported");
    Handle token;
    HANDLE raw = nullptr;
    auto user = Wide(i.kind == AccountKind::MicrosoftAccount ? i.qualified : i.username);
    auto domain = Wide(i.domain);
    BOOL ok = LogonUserW(user.c_str(), i.kind == AccountKind::MicrosoftAccount ? nullptr : domain.c_str(),
                         password.c_str(), LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &raw);
    Check(ok, "credential.validation");
    token.reset(raw);
    if (TokenSid(token.get()) != i.sid)
        throw std::runtime_error("identity.mismatch");
}
} // namespace fl
