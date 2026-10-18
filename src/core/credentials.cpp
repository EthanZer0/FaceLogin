#include "fl/credentials.hpp"
#include <ntsecapi.h>
#include <wincred.h>
namespace fl
{
ULONG CredentialApis::Negotiate()
{
    HANDLE lsa = nullptr;
    NTSTATUS s = LsaConnectUntrusted(&lsa);
    if (s)
        throw std::runtime_error("credential.lsa");
    char text[] = "Negotiate";
    LSA_STRING name{9, 10, text};
    ULONG id = 0;
    s = LsaLookupAuthenticationPackage(lsa, &name, &id);
    LsaDeregisterLogonProcess(lsa);
    if (s)
        throw std::runtime_error("credential.package");
    return id;
}
Secret CredentialApis::Protect(const Secret &secret)
{
    if (secret.view().empty())
        return Secret{};
    Secret input(secret.view());
    DWORD n = 0;
    CredProtectW(FALSE, const_cast<wchar_t *>(input.c_str()), static_cast<DWORD>(input.view().size() + 1),
                 nullptr, &n, nullptr);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !n)
        throw std::runtime_error("credential.protect");
    std::vector<wchar_t> out(n);
    if (!CredProtectW(FALSE, const_cast<wchar_t *>(input.c_str()),
                      static_cast<DWORD>(input.view().size() + 1), out.data(), &n, nullptr))
    {
        Wipe(out);
        throw std::runtime_error("credential.protect");
    }
    Secret result(std::wstring_view(out.data()));
    Wipe(out);
    return result;
}
std::vector<BYTE> CredentialApis::PackProvider(const std::wstring &qualified, const Secret &password)
{
    DWORD n = 0;
    constexpr DWORD flags = CRED_PACK_PROTECTED_CREDENTIALS | CRED_PACK_ID_PROVIDER_CREDENTIALS;
    CredPackAuthenticationBufferW(flags, const_cast<wchar_t *>(qualified.c_str()),
                                  const_cast<wchar_t *>(password.c_str()), nullptr, &n);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !n)
        throw std::runtime_error("credential.pack");
    std::vector<BYTE> b(n);
    if (!CredPackAuthenticationBufferW(flags, const_cast<wchar_t *>(qualified.c_str()),
                                       const_cast<wchar_t *>(password.c_str()), b.data(), &n))
    {
        Wipe(b);
        throw std::runtime_error("credential.pack");
    }
    b.resize(n);
    return b;
}
PackedCredential Serialize(const Identity &i, const Secret &password,
                           CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario, CredentialApis &api)
{
    if (scenario != CPUS_LOGON && scenario != CPUS_UNLOCK_WORKSTATION)
        throw std::runtime_error("credential.scenario");
    if (!i.verified || i.kind == AccountKind::Unknown || i.kind == AccountKind::Entra)
        throw std::runtime_error("identity.unsupported");
    PackedCredential result;
    result.package = api.Negotiate();
    auto protectedPassword = api.Protect(password);
    if (i.kind == AccountKind::MicrosoftAccount)
    {
        if (!i.qualified.starts_with("MicrosoftAccount\\"))
            throw std::runtime_error("identity.qualified");
        result.bytes = api.PackProvider(Wide(i.qualified), protectedPassword);
        return result;
    }
    auto domain = Wide(i.domain), username = Wide(i.username);
    if (domain.empty() || username.empty())
        throw std::runtime_error("identity.unresolved");
    std::wstring_view values[] = {domain, username, protectedPassword.view()};
    size_t size = sizeof(KERB_INTERACTIVE_UNLOCK_LOGON);
    for (auto v : values)
    {
        if (v.size() > USHRT_MAX / sizeof(wchar_t))
            throw std::runtime_error("credential.length");
        size += v.size() * sizeof(wchar_t);
    }
    result.bytes.resize(size);
    auto *logon = reinterpret_cast<KERB_INTERACTIVE_UNLOCK_LOGON *>(result.bytes.data());
    logon->Logon.MessageType = scenario == CPUS_LOGON ? KerbInteractiveLogon : KerbWorkstationUnlockLogon;
    UNICODE_STRING *fields[] = {&logon->Logon.LogonDomainName, &logon->Logon.UserName,
                                &logon->Logon.Password};
    size_t offset = sizeof(*logon);
    for (size_t k = 0; k < 3; k++)
    {
        auto &f = *fields[k];
        f.Length = f.MaximumLength = static_cast<USHORT>(values[k].size() * sizeof(wchar_t));
        f.Buffer = reinterpret_cast<PWSTR>(offset);
        memcpy(result.bytes.data() + offset, values[k].data(), f.Length);
        offset += f.Length;
    }
    return result;
}
} // namespace fl
