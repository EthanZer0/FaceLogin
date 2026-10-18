#pragma once
#include "identity.hpp"
#include <credentialprovider.h>
namespace fl
{
struct CredentialApis
{
    virtual ~CredentialApis() = default;
    virtual ULONG Negotiate();
    virtual Secret Protect(const Secret &);
    virtual std::vector<BYTE> PackProvider(const std::wstring &, const Secret &);
};
struct PackedCredential
{
    PackedCredential() = default;
    PackedCredential(const PackedCredential &) = delete;
    PackedCredential &operator=(const PackedCredential &) = delete;
    PackedCredential(PackedCredential &&) = default;
    std::vector<BYTE> bytes;
    ULONG package = 0;
    ~PackedCredential()
    {
        Wipe(bytes);
    }
};
PackedCredential Serialize(const Identity &, const Secret &, CREDENTIAL_PROVIDER_USAGE_SCENARIO,
                           CredentialApis &);
} // namespace fl
