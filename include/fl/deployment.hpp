#pragma once
#include "base.hpp"
#include <functional>
namespace fl::deployment
{
inline constexpr DWORD ModelNotReady = 20, ServiceFailed = 21, InstallRequired = 22, HealthFailed = 23,
                       Busy = 24, RollbackFailed = 25, RepairShortcuts = 27;
inline bool HasCompatibleEnrollment(const Json &profileData)
{
    const auto faces = profileData.find("faces");
    if (faces == profileData.end() || !faces->is_array())
        return false;
    return std::any_of(faces->begin(), faces->end(), [](const Json &profile) {
        return profile.is_object() && profile.value("compatible", false) && !profile.value("damaged", false);
    });
}
struct Steps
{
    std::function<void()> prepare, start, health, backup, enable, undoProvider, restoreLegacy;
};
inline void Run(const Steps &steps, bool previouslyEnabled)
{
    steps.prepare();
    steps.start();
    steps.health();
    try
    {
        steps.backup();
        steps.enable();
    }
    catch (...)
    {
        auto failure = std::current_exception();
        bool restored = true;
        if (!previouslyEnabled)
            try
            {
                steps.undoProvider();
            }
            catch (...)
            {
                restored = false;
            }
        try
        {
            steps.restoreLegacy();
        }
        catch (...)
        {
            restored = false;
        }
        if (!restored)
            throw std::runtime_error("deployment.rollbackFailed");
        std::rethrow_exception(failure);
    }
}
inline DWORD ExitCode(std::string_view error)
{
    error = error.substr(0, error.find(':'));
    if (error == "model.wrongPack")
        return 28;
    if (error == "model.archiveInvalid")
        return 29;
    if (error == "deploy.restartRequired")
        return 26;
    if (error == "deploy.modelNotReady")
        return ModelNotReady;
    if ((error == "deploy.untrustedInstallDirectory" || error == "deployment.installRequired"))
        return InstallRequired;
    if (error == "deployment.healthFailed")
        return HealthFailed;
    if (error == "deployment.busy")
        return Busy;
    if (error == "deployment.rollbackFailed")
        return RollbackFailed;
    if (error.starts_with("deploy.start") || error.starts_with("deploy.service") || error == "deploy.scm" ||
        error == "deploy.configure")
        return ServiceFailed;
    return 1;
}
inline const char *Error(bool launched, DWORD launchError, DWORD wait, DWORD exit)
{
    if (!launched)
        return launchError == ERROR_CANCELLED ? "deployment.cancelled" : "deployment.failed";
    if (wait == WAIT_TIMEOUT)
        return "deployment.timeout";
    if (wait != WAIT_OBJECT_0)
        return "deployment.failed";
    switch (exit)
    {
    case 0:
        return nullptr;
    case ModelNotReady:
        return "deployment.modelRequired";
    case ServiceFailed:
        return "deployment.serviceFailed";
    case InstallRequired:
        return "deployment.installRequired";
    case HealthFailed:
        return "deployment.healthFailed";
    case Busy:
        return "deployment.busy";
    case RollbackFailed:
        return "deployment.rollbackFailed";
    default:
        return "deployment.failed";
    }
}
} // namespace fl::deployment
