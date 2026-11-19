#pragma once
#include <credentialprovider.h>
#include <stdexcept>
#include <string>
#include <utility>
namespace fl::auth
{
inline CREDENTIAL_PROVIDER_USAGE_SCENARIO ValidateScenario(int scenario)
{
    if (scenario != CPUS_LOGON && scenario != CPUS_UNLOCK_WORKSTATION)
        throw std::runtime_error("auth.scenario");
    return static_cast<CREDENTIAL_PROVIDER_USAGE_SCENARIO>(scenario);
}

// An empty verified owner means Windows explicitly reports no logged-on user.
inline std::string BoundOwner(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario, std::string verifiedOwner)
{
    if (scenario == CPUS_UNLOCK_WORKSTATION && verifiedOwner.empty())
        throw std::runtime_error("auth.sessionOwner");
    return verifiedOwner;
}
} // namespace fl::auth
