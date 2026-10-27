#pragma once
#include "base.hpp"
#include <shlobj.h>
namespace fl::console
{
inline bool TrustedInstallation()
{
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &raw)))
        return false;
    std::filesystem::path known(raw);
    CoTaskMemFree(raw);
    std::error_code error;
    auto root = std::filesystem::weakly_canonical(known, error);
    if (error)
        return false;
    auto directory = std::filesystem::weakly_canonical(ExeDir(), error);
    if (error)
        return false;
    return CompareStringOrdinal(directory.parent_path().c_str(), -1, root.c_str(), -1, TRUE) == CSTR_EQUAL;
}
inline Json DeploymentStatus()
{
    auto key = std::wstring(
                   L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\") +
               ProviderGuidText;
    HKEY registration = nullptr;
    auto result =
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &registration);
    if (registration)
        RegCloseKey(registration);
    if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND)
        throw std::runtime_error("deployment.statusFailed");
    std::string state = "missing";
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        throw std::runtime_error("deployment.statusFailed");
    SC_HANDLE service = OpenServiceW(manager, ServiceName, SERVICE_QUERY_STATUS);
    DWORD openError = service ? ERROR_SUCCESS : GetLastError();
    if (service)
    {
        SERVICE_STATUS status{};
        bool ok = QueryServiceStatus(service, &status) != FALSE;
        CloseServiceHandle(service);
        CloseServiceHandle(manager);
        if (!ok)
            throw std::runtime_error("deployment.statusFailed");
        state = status.dwCurrentState == SERVICE_RUNNING   ? "running"
                : status.dwCurrentState == SERVICE_STOPPED ? "stopped"
                                                           : "transitioning";
    }
    else
    {
        CloseServiceHandle(manager);
        if (openError != ERROR_SERVICE_DOES_NOT_EXIST)
            throw std::runtime_error("deployment.statusFailed");
    }
    return {
        {"enabled", result == ERROR_SUCCESS}, {"service", state}, {"trustedInstall", TrustedInstallation()}};
}
} // namespace fl::console
