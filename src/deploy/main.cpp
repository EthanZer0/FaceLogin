#include "fl/protocol.hpp"
#include "fl/model.hpp"
#include "fl/identity.hpp"
#include "fl/deployment.hpp"
#include "fl/console_deployment.hpp"
#include "setup.hpp"
#include <sddl.h>
#include <aclapi.h>
#include <iostream>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
namespace
{
const wchar_t LegacyProvider[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential "
                                 L"Providers\\{B8F4C7A1-3D5E-4F2B-A9C6-1D8E7F3A5B2C}";
struct ServiceHandle
{
    SC_HANDLE value = nullptr;
    explicit ServiceHandle(SC_HANDLE h) : value(h)
    {
        fl::Check(h != nullptr, "deploy.scm");
    }
    ~ServiceHandle()
    {
        if (value)
            CloseServiceHandle(value);
    }
};
void Admin()
{
    HANDLE raw = nullptr;
    fl::Check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &raw), "deploy.token");
    fl::Handle token(raw);
    HANDLE impersonation = nullptr;
    fl::Check(DuplicateToken(raw, SecurityIdentification, &impersonation), "deploy.token");
    fl::Handle copy(impersonation);
    if (!fl::IsAdmin(copy.get()))
        throw std::runtime_error("deploy.adminRequired");
}
void Secure(const std::filesystem::path &p, bool userRead)
{
    std::filesystem::create_directories(p);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    fl::Check(ConvertStringSecurityDescriptorToSecurityDescriptorW(
                  userRead ? L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;GRGX;;;BU)"
                           : L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",
                  SDDL_REVISION_1, &descriptor, nullptr),
              "deploy.acl");
    BOOL present = FALSE, defaulted = FALSE;
    PACL acl = nullptr;
    GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted);
    auto error = SetNamedSecurityInfoW(const_cast<wchar_t *>(p.c_str()), SE_FILE_OBJECT,
                                       DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                       nullptr, nullptr, acl, nullptr);
    LocalFree(descriptor);
    if (error)
        throw std::runtime_error("deploy.acl");
}
void Registration(bool enable, const std::filesystem::path &directory = fl::ExeDir())
{
    if (!enable)
    {
        auto registration =
            std::wstring(
                L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\Credential Providers\\") +
            fl::ProviderGuidText;
        auto clsid = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + fl::ProviderGuidText;
        for (const auto &key : {registration, clsid})
        {
            auto status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, key.c_str());
            if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND)
                throw std::runtime_error("deploy.unregister");
        }
        return;
    }
    auto dll = directory / L"FaceLoginCredentialProvider.dll";
    HMODULE module =
        LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    fl::Check(module != nullptr, "deploy.provider");
    auto fn = reinterpret_cast<HRESULT(WINAPI *)()>(
        GetProcAddress(module, enable ? "DllRegisterServer" : "DllUnregisterServer"));
    HRESULT hr = fn ? fn() : E_FAIL;
    FreeLibrary(module);
    if (FAILED(hr))
        throw std::runtime_error("deploy.register");
}
void Stop(SC_HANDLE manager, const wchar_t *name)
{
    SC_HANDLE handle = OpenServiceW(manager, name, SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!handle)
    {
        if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST)
            return;
        throw std::runtime_error("deploy.openService");
    }
    ServiceHandle service(handle);
    SERVICE_STATUS status{};
    ControlService(handle, SERVICE_CONTROL_STOP, &status);
    ULONGLONG deadline = GetTickCount64() + 30000;
    do
    {
        fl::Check(QueryServiceStatus(handle, &status), "deploy.serviceStatus");
        if (status.dwCurrentState == SERVICE_STOPPED)
            return;
        Sleep(100);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error("deploy.stopTimeout");
}
void Start(SC_HANDLE manager, const wchar_t *name)
{
    ServiceHandle service(OpenServiceW(manager, name, SERVICE_START | SERVICE_QUERY_STATUS));
    if (!StartServiceW(service.value, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        throw std::runtime_error("deploy.startService");
    SERVICE_STATUS status{};
    ULONGLONG deadline = GetTickCount64() + 30000;
    do
    {
        fl::Check(QueryServiceStatus(service.value, &status), "deploy.status");
        if (status.dwCurrentState == SERVICE_RUNNING)
            return;
        if (status.dwCurrentState == SERVICE_STOPPED)
            throw std::runtime_error("deploy.serviceFailed");
        Sleep(100);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error("deploy.startTimeout");
}
bool ExistsKey(const wchar_t *path)
{
    HKEY key = nullptr;
    auto s = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key);
    if (!s)
        RegCloseKey(key);
    return s == ERROR_SUCCESS;
}
bool ExistsKeyView(const wchar_t *path, REGSAM view)
{
    HKEY key = nullptr;
    auto s = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | view, &key);
    if (!s)
        RegCloseKey(key);
    return s == ERROR_SUCCESS;
}
bool LegacyV2Installed()
{
    // The 2.x custom installer used HKLM\SOFTWARE\FaceLogin, a separate
    // Provider CLSID and the FaceLoginService service. Any of these means the
    // machine is not eligible for the v3 installer's data-preserving upgrade.
    for (auto view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY})
        if (ExistsKeyView(L"SOFTWARE\\FaceLogin", view) || ExistsKeyView(LegacyProvider, view))
            return true;
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        throw std::runtime_error("deploy.scm");
    SC_HANDLE service = OpenServiceW(manager, L"FaceLoginService", SERVICE_QUERY_STATUS);
    const DWORD error = service ? ERROR_SUCCESS : GetLastError();
    if (service)
        CloseServiceHandle(service);
    CloseServiceHandle(manager);
    if (error != ERROR_SUCCESS && error != ERROR_SERVICE_DOES_NOT_EXIST)
        throw std::runtime_error("deploy.openService");
    return error == ERROR_SUCCESS;
}
void BackupLegacy(SC_HANDLE manager)
{
    auto backup = fl::DataDir() / "backups" / "legacy-registration.hiv";
    if (ExistsKey(LegacyProvider) && !std::filesystem::exists(backup))
    {
        // RegSaveKey requires backup privilege; a failed backup aborts activation.
        HANDLE raw = nullptr;
        fl::Check(OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &raw),
                  "deploy.backupToken");
        fl::Handle token(raw);
        TOKEN_PRIVILEGES privileges{};
        privileges.PrivilegeCount = 1;
        fl::Check(LookupPrivilegeValueW(nullptr, SE_BACKUP_NAME, &privileges.Privileges[0].Luid),
                  "deploy.backupPrivilege");
        privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        SetLastError(ERROR_SUCCESS);
        fl::Check(AdjustTokenPrivileges(raw, FALSE, &privileges, 0, nullptr, nullptr) &&
                      GetLastError() == ERROR_SUCCESS,
                  "deploy.backupPrivilege");
        HKEY key = nullptr;
        fl::Check(RegOpenKeyExW(HKEY_LOCAL_MACHINE, LegacyProvider, 0, KEY_READ, &key) == ERROR_SUCCESS,
                  "deploy.legacyKey");
        auto error = RegSaveKeyW(key, backup.c_str(), nullptr);
        RegCloseKey(key);
        if (error)
            throw std::runtime_error("deploy.legacyBackup");
    }
    fl::Json state{{"provider", ExistsKey(LegacyProvider)}, {"serviceRunning", false}};
    SC_HANDLE old = OpenServiceW(manager, L"FaceLoginService", SERVICE_QUERY_STATUS);
    if (old)
    {
        SERVICE_STATUS status{};
        QueryServiceStatus(old, &status);
        state["serviceRunning"] = status.dwCurrentState == SERVICE_RUNNING;
        CloseServiceHandle(old);
    }
    auto statePath = fl::DataDir() / "backups" / "legacy-state.json";
    if (!std::filesystem::exists(statePath))
    {
        std::ofstream out(statePath);
        out << state.dump();
        out.flush();
        if (!out.good())
            throw std::runtime_error("deploy.legacyBackup");
    }
    Stop(manager, L"FaceLoginService");
    if (ExistsKey(LegacyProvider))
    {
        auto error = RegDeleteTreeW(HKEY_LOCAL_MACHINE, LegacyProvider);
        if (error)
            throw std::runtime_error("deploy.legacyDisable");
    }
}
void RestoreLegacy(SC_HANDLE manager, std::optional<fl::Json> snapshot = std::nullopt)
{
    auto path = fl::DataDir() / "backups" / "legacy-state.json";
    if (!snapshot && !std::filesystem::exists(path))
        return;
    auto state = snapshot ? *snapshot : fl::ReadJson(path);
    if (state.value("provider", false) && !ExistsKey(LegacyProvider))
    {
        auto backup = fl::DataDir() / "backups" / "legacy-registration.hiv";
        if (!std::filesystem::exists(backup))
            throw std::runtime_error("deploy.legacyBackupMissing");
        HANDLE raw = nullptr;
        fl::Check(OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &raw),
                  "deploy.restoreToken");
        fl::Handle token(raw);
        TOKEN_PRIVILEGES privileges{};
        privileges.PrivilegeCount = 1;
        fl::Check(LookupPrivilegeValueW(nullptr, SE_RESTORE_NAME, &privileges.Privileges[0].Luid),
                  "deploy.restorePrivilege");
        privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        SetLastError(ERROR_SUCCESS);
        fl::Check(AdjustTokenPrivileges(raw, FALSE, &privileges, 0, nullptr, nullptr) &&
                      GetLastError() == ERROR_SUCCESS,
                  "deploy.restorePrivilege");
        HKEY key = nullptr;
        fl::Check(RegCreateKeyExW(HKEY_LOCAL_MACHINE, LegacyProvider, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                                  &key, nullptr) == ERROR_SUCCESS,
                  "deploy.restore");
        auto error = RegRestoreKeyW(key, backup.c_str(), REG_FORCE_RESTORE);
        RegCloseKey(key);
        if (error)
            throw std::runtime_error("deploy.restore");
    }
    if (state.value("serviceRunning", false))
        Start(manager, L"FaceLoginService");
}
void InstallService(SC_HANDLE manager)
{
    fl::installation::PrepareLayout(fl::ExeDir());
    auto exe = fl::ExeDir() / L"FaceLoginBroker.exe";
    auto binary = L"\"" + exe.wstring() + L"\"";
    SC_HANDLE existing = OpenServiceW(manager, fl::ServiceName, SERVICE_CHANGE_CONFIG);
    if (existing)
    {
        ServiceHandle handle(existing);
        Stop(manager, fl::ServiceName);
        fl::Check(ChangeServiceConfigW(existing, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                                       binary.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr),
                  "deploy.configure");
    }
    else
    {
        ServiceHandle handle(CreateServiceW(manager, fl::ServiceName, L"FaceLogin 3 Broker",
                                            SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START,
                                            SERVICE_ERROR_NORMAL, binary.c_str(), nullptr, nullptr, nullptr,
                                            L"LocalSystem", nullptr));
    }
    Start(manager, fl::ServiceName);
}
fl::Json LegacyState(SC_HANDLE manager)
{
    fl::Json state{{"provider", ExistsKey(LegacyProvider)}, {"serviceRunning", false}};
    SC_HANDLE raw = OpenServiceW(manager, L"FaceLoginService", SERVICE_QUERY_STATUS);
    if (raw)
    {
        ServiceHandle handle(raw);
        SERVICE_STATUS status{};
        fl::Check(QueryServiceStatus(raw, &status), "deploy.serviceStatus");
        state["serviceRunning"] = status.dwCurrentState == SERVICE_RUNNING;
    }
    else if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST)
        throw std::runtime_error("deploy.openService");
    return state;
}
void PrepareDeployment(SC_HANDLE manager)
{
    if (!fl::console::TrustedInstallation())
        throw std::runtime_error("deploy.untrustedInstallDirectory");
    for (auto name : {L"FaceLoginBroker.exe", L"FaceLoginCredentialProvider.dll", L"FaceLoginVision.exe",
                      L"FaceLoginCapture.exe", L"onnxruntime.dll", L"onnxruntime_providers_shared.dll"})
        if (!std::filesystem::is_regular_file(fl::ExeDir() / name))
            throw std::runtime_error("deployment.installRequired");
    SC_HANDLE raw = OpenServiceW(manager, fl::ServiceName, SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG);
    if (!raw)
    {
        if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST)
            throw std::runtime_error("deploy.scm");
        InstallService(manager);
        return;
    }
    ServiceHandle service(raw);
    DWORD required = 0;
    QueryServiceConfigW(raw, nullptr, 0, &required);
    std::vector<BYTE> buffer(required);
    fl::Check(required && QueryServiceConfigW(raw, reinterpret_cast<QUERY_SERVICE_CONFIGW *>(buffer.data()),
                                              required, &required),
              "deploy.serviceConfig");
    auto config = reinterpret_cast<QUERY_SERVICE_CONFIGW *>(buffer.data());
    auto expected = L"\"" + (fl::ExeDir() / L"FaceLoginBroker.exe").wstring() + L"\"";
    if (CompareStringOrdinal(config->lpBinaryPathName, -1, expected.c_str(), -1, TRUE) != CSTR_EQUAL ||
        CompareStringOrdinal(config->lpServiceStartName, -1, L"LocalSystem", -1, TRUE) != CSTR_EQUAL ||
        config->dwServiceType != SERVICE_WIN32_OWN_PROCESS)
        throw std::runtime_error("deploy.serviceConfig");
    fl::Check(ChangeServiceConfigW(raw, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE, nullptr,
                                   nullptr, nullptr, nullptr, nullptr, nullptr, nullptr),
              "deploy.configure");
}
void WaitForHealth(bool requireUnifiedLayout = false)
{
    auto deadline = GetTickCount64() + 15000;
    do
    {
        fl::Json health;
        try
        {
            health = fl::Body(fl::Call(fl::Message::Health, fl::Json::object(), 0, 5000));
        }
        catch (...)
        {
            Sleep(250);
            continue;
        }
        if (health.value("ok", false))
        {
            if (requireUnifiedLayout && health.at("data").value("dataLayout", 0) != 2)
                throw std::runtime_error("deployment.healthFailed");
            if (!health.at("data").value("modelReady", false))
                throw std::runtime_error("deploy.modelNotReady");
            return;
        }
        Sleep(250);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error("deployment.healthFailed");
}

struct ExistingService
{
    std::wstring command;
    DWORD startType = SERVICE_AUTO_START;
    bool running = false;
};

ExistingService InstalledService(SC_HANDLE manager)
{
    auto raw = OpenServiceW(manager, fl::ServiceName, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS);
    if (!raw)
    {
        if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST)
            return {};
        throw std::runtime_error("deploy.openService");
    }
    ServiceHandle service(raw);
    DWORD bytes = 0;
    QueryServiceConfigW(raw, nullptr, 0, &bytes);
    std::vector<BYTE> buffer(bytes);
    auto *config = reinterpret_cast<QUERY_SERVICE_CONFIGW *>(buffer.data());
    fl::Check(bytes && QueryServiceConfigW(raw, config, bytes, &bytes), "deploy.serviceConfig");
    SERVICE_STATUS status{};
    fl::Check(QueryServiceStatus(raw, &status), "deploy.serviceStatus");
    if (_wcsicmp(config->lpServiceStartName, L"LocalSystem") != 0 ||
        config->dwServiceType != SERVICE_WIN32_OWN_PROCESS)
        throw std::runtime_error("deploy.serviceConfig");
    return {config->lpBinaryPathName, config->dwStartType, status.dwCurrentState != SERVICE_STOPPED};
}
std::wstring BrokerCommand(const std::filesystem::path &root)
{
    return L"\"" + (root / L"FaceLoginBroker.exe").wstring() + L"\"";
}
bool SamePath(const std::filesystem::path &a, const std::filesystem::path &b)
{
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}
std::filesystem::path UpgradeDirectory(const std::filesystem::path &target)
{
    return target / L"data" / L"private" / L"backups" / L"install-pending";
}
bool ProviderEnabled()
{
    return fl::console::DeploymentStatus().value("enabled", false);
}
void CheckProviderPath(const std::filesystem::path &previous)
{
    if (!ProviderEnabled())
        return;
    if (previous.empty())
        throw std::runtime_error("deploy.installConflict");
    const auto key = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + fl::ProviderGuidText + L"\\InprocServer32";
    wchar_t value[32768]{};
    DWORD bytes = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), nullptr, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                     nullptr, value, &bytes) != ERROR_SUCCESS ||
        !SamePath(value, previous / L"FaceLoginCredentialProvider.dll"))
        throw std::runtime_error("deploy.installConflict");
}
void CheckInstallTargets(const std::filesystem::path &target, const std::filesystem::path &previous)
{
    fl::installation::CheckDirectory(target, true);
    if (std::filesystem::exists(target))
    {
        fl::installation::CheckInstalledFiles(target);
        fl::installation::CheckDataPaths(target);
    }
    if (!previous.empty())
    {
        fl::installation::CheckInstalledFiles(previous);
        fl::installation::CheckDataPaths(previous);
        if (!std::filesystem::is_regular_file(previous / L"FaceLoginDeploy.exe"))
            throw std::runtime_error("deploy.installConflict");
    }
    const auto registered = fl::installation::ReadInstallDir();
    if (!registered.empty() && (previous.empty() || !SamePath(registered, previous)))
        throw std::runtime_error("deploy.installConflict");
    if ((previous.empty() || !SamePath(target, previous)) && std::filesystem::exists(target))
        for (const auto &entry : std::filesystem::directory_iterator(target))
            if (entry.path().filename() != L"data")
                throw std::runtime_error("deploy.installConflict");
}
std::vector<std::string> OldUninstallers(const std::filesystem::path &previous)
{
    std::vector<std::string> names;
    for (const auto &file : std::filesystem::directory_iterator(previous))
    {
        const auto name = file.path().filename().wstring();
        if (name.size() == 12 && name.starts_with(L"unins") && name.ends_with(L".exe") &&
            name.substr(5, 3).find_first_not_of(L"0123456789") == std::wstring::npos && file.is_regular_file())
            names.push_back(fl::Utf8(name));
    }
    return names;
}
void SetOldUninstallers(const std::filesystem::path &previous, const fl::Json &state, bool retire)
{
    for (const auto &name : state.at("uninstallers"))
    {
        const auto original = previous / fl::Wide(name.get<std::string>());
        const auto archived = previous / (original.filename().wstring() + L".migrated");
        if (retire)
            std::filesystem::rename(original, archived);
        else if (std::filesystem::exists(archived))
            std::filesystem::rename(archived, original);
    }
}
void PrepareSetup(SC_HANDLE manager, const std::filesystem::path &target, const std::filesystem::path &previous,
                  const std::filesystem::path &model, bool full)
{
    namespace fs = std::filesystem;
    CheckInstallTargets(target, previous);
    auto prior = InstalledService(manager);
    if (!prior.command.empty() && (previous.empty() || _wcsicmp(prior.command.c_str(), BrokerCommand(previous).c_str())))
        throw std::runtime_error("deploy.installConflict");
    CheckProviderPath(previous);
    const bool enabled = ProviderEnabled();
    const bool inplace = !previous.empty() && SamePath(target, previous);
    if (inplace && fs::exists(previous / L"FaceLoginCredentialProvider.dll"))
    {
        // Replacing a Provider that LogonUI is still loading must wait until
        // Windows releases it. Check before stopping the active service.
        const auto dll = previous / L"FaceLoginCredentialProvider.dll";
        fl::Handle writable(CreateFileW(dll.c_str(), GENERIC_WRITE | DELETE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        auto error = writable ? ERROR_SUCCESS : GetLastError();
        if (error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED || error == ERROR_LOCK_VIOLATION)
            throw std::runtime_error("deploy.restartRequired");
        fl::Check(static_cast<bool>(writable), "deploy.provider");
    }
    fl::installation::PrepareLayout(target);
    const auto backup = UpgradeDirectory(target);
    if (fs::exists(backup))
        throw std::runtime_error("deploy.pendingInstall");
    const auto selected = fl::setup::CheckModel(target, previous);
    if (!selected.ready && model.empty() && !full)
        throw std::runtime_error("deploy.modelNotReady");
    if (!selected.ready && !model.empty() && fl::ModelManifest::Load(model).id != selected.id)
        throw std::runtime_error("deploy.modelNotReady");
    fl::installation::CreateProtectedDirectory(backup, false);
    try
    {
        if (inplace)
            fl::setup::CopyPayload(previous, backup / L"program", full);
        fl::Json modelPresence = fl::Json::object();
        for (const auto *id : {"buffalo_l", "antelopev2"})
            modelPresence[id] = fs::exists(target / L"data" / L"models" / id);
        auto state = fl::Json{{"previous", fl::Utf8(previous.wstring())}, {"service", fl::Utf8(prior.command)},
                              {"startType", prior.startType}, {"running", prior.running}, {"provider", enabled},
                              {"hadDatabase", fs::exists(target / L"data" / L"private" / L"accounts.sqlite")},
                              {"model", selected.id}, {"modelPresence", std::move(modelPresence)},
                              {"uninstallers", !inplace && !previous.empty() ? OldUninstallers(previous)
                                                                            : std::vector<std::string>{}}};
        std::ofstream record(backup / L"state.json", std::ios::binary);
        record << state.dump();
        record.close();
        if (!record)
            throw std::runtime_error("deploy.installRecord");
    }
    catch (...)
    {
        std::error_code error;
        fs::remove_all(backup, error);
        throw;
    }
    Stop(manager, fl::ServiceName);
    fl::setup::Migrate(target, previous, model);
}
void CompleteSetup(SC_HANDLE manager, const std::wstring &version, bool full)
{
    namespace fs = std::filesystem;
    const auto target = fl::installation::CheckDirectory(fl::ExeDir());
    fl::installation::CheckDataPaths(target);
    const auto backup = UpgradeDirectory(target);
    const auto state = fl::ReadJson(backup / L"state.json");
    const auto previous = fs::path(fl::Wide(state.at("previous").get<std::string>()));
    if (full)
    {
        fl::VerifyBundledModels(target / L"bundled-models");
        if (!fl::setup::CheckModel(target, previous).ready)
        {
            const auto id = state.at("model").get<std::string>();
            fl::setup::CopyModel(target / L"bundled-models" / id, target / L"data" / L"models" / id, id);
        }
    }
    InstallService(manager);
    WaitForHealth(true);
    if (state.at("provider").get<bool>() && !SamePath(target, previous))
        Registration(true);
    SetOldUninstallers(previous, state, true);
    if (!state.at("running").get<bool>() && !state.at("service").get<std::string>().empty())
    {
        Stop(manager, fl::ServiceName);
        ServiceHandle service(OpenServiceW(manager, fl::ServiceName, SERVICE_CHANGE_CONFIG));
        fl::Check(ChangeServiceConfigW(service.value, SERVICE_NO_CHANGE, state.at("startType").get<DWORD>(),
                                       SERVICE_NO_CHANGE, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                       nullptr), "deploy.configure");
    }
    fl::installation::Record(target, version);
    // Retained model copies sit under the protected directory until the
    // newly installed Broker has verified the active package.
    for (const auto *id : {L"buffalo_l.setup-previous", L"antelopev2.setup-previous"})
    {
        std::error_code error;
        fs::remove_all(fl::ModelDataDir() / id, error);
    }
    std::error_code error;
    fs::remove_all(backup, error);
}
void RestoreSetup(SC_HANDLE manager, const std::filesystem::path &target)
{
    namespace fs = std::filesystem;
    fl::installation::CheckDirectory(target, true);
    fl::installation::CheckDataPaths(target);
    const auto backup = UpgradeDirectory(target);
    const auto file = backup / L"state.json";
    if (!fs::exists(file))
        return;
    const auto state = fl::ReadJson(file);
    const auto previous = fs::path(fl::Wide(state.at("previous").get<std::string>()));
    const auto servicePath = fl::Wide(state.at("service").get<std::string>());
    Stop(manager, fl::ServiceName);
    if (fs::exists(backup / L"program"))
        fl::setup::CopyPayload(backup / L"program", target);
    SetOldUninstallers(previous, state, false);
    if (state.at("provider").get<bool>() && !SamePath(target, previous))
        Registration(true, previous);
    if (!state.at("hadDatabase").get<bool>())
    {
        const auto db = target / L"data" / L"private";
        for (const auto *name : {L"accounts.sqlite", L"accounts.sqlite-journal", L"accounts.sqlite.setup"})
            fs::remove(db / name);
    }
    const auto models = target / L"data" / L"models";
    for (const auto *id : {L"buffalo_l", L"antelopev2"})
    {
        const auto saved = models / (std::wstring(id) + L".setup-previous");
        if (fs::exists(saved))
        {
            fs::remove_all(models / id);
            fs::rename(saved, models / id);
        }
        else if (!state.at("modelPresence").at(fl::Utf8(id)).get<bool>())
            fs::remove_all(models / id);
    }
    auto raw = OpenServiceW(manager, fl::ServiceName, SERVICE_CHANGE_CONFIG | DELETE);
    if (raw)
    {
        ServiceHandle service(raw);
        if (servicePath.empty())
            fl::Check(DeleteService(raw), "deploy.deleteService");
        else
            fl::Check(ChangeServiceConfigW(raw, SERVICE_NO_CHANGE, state.at("startType").get<DWORD>(),
                                           SERVICE_NO_CHANGE, servicePath.c_str(), nullptr, nullptr, nullptr,
                                           nullptr, nullptr, nullptr), "deploy.configure");
    }
    else if (!servicePath.empty() || GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST)
        throw std::runtime_error("deployment.rollbackFailed");
    if (state.at("running").get<bool>())
        Start(manager, fl::ServiceName);
    fs::remove_all(backup);
}

void SetServiceImage(SC_HANDLE manager, const std::wstring &image, DWORD startType)
{
    ServiceHandle service(OpenServiceW(manager, fl::ServiceName, SERVICE_CHANGE_CONFIG));
    fl::Check(ChangeServiceConfigW(service.value, SERVICE_NO_CHANGE, startType, SERVICE_NO_CHANGE, image.c_str(),
                                   nullptr, nullptr, nullptr, nullptr, nullptr, nullptr), "deploy.configure");
}

void SetProviderImage(const std::filesystem::path &image)
{
    const auto key = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + fl::ProviderGuidText + L"\\InprocServer32";
    HKEY raw = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &raw) != ERROR_SUCCESS)
        throw std::runtime_error("deploy.provider");
    const auto size = static_cast<DWORD>((image.native().size() + 1) * sizeof(wchar_t));
    const auto result = RegSetValueExW(raw, nullptr, 0, REG_SZ, reinterpret_cast<const BYTE *>(image.c_str()), size);
    RegCloseKey(raw);
    if (result != ERROR_SUCCESS)
        throw std::runtime_error("deploy.provider");
}

constexpr wchar_t UninstallKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"
                                   L"{CA82F593-3B1A-4F3E-B5E0-626A30300002}_is1";

void RefreshInstalledLocation(const std::filesystem::path &target)
{
    HKEY raw = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, UninstallKey, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &raw) != ERROR_SUCCESS)
        return;
    const auto size = static_cast<DWORD>((target.native().size() + 1) * sizeof(wchar_t));
    auto result = RegSetValueExW(raw, L"InstallLocation", 0, REG_SZ,
                                 reinterpret_cast<const BYTE *>(target.c_str()), size);
    // The old Inno uninstall log contains absolute paths. A subsequent Setup
    // run creates a new uninstall record for the relocated installation.
    for (const wchar_t *value : {L"UninstallString", L"QuietUninstallString", L"ModifyPath"})
    {
        const auto deleted = RegDeleteValueW(raw, value);
        if (deleted != ERROR_SUCCESS && deleted != ERROR_FILE_NOT_FOUND)
            result = deleted;
    }
    RegCloseKey(raw);
    if (result != ERROR_SUCCESS)
        throw std::runtime_error("deploy.installRecord");
}

void RefreshShortcuts(const std::filesystem::path &previous, const std::filesystem::path &target)
{
    PWSTR commonPrograms = nullptr;
    fl::Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_CommonPrograms, 0, nullptr, &commonPrograms)), "deploy.shortcuts");
    auto folder = std::filesystem::path(commonPrograms);
    CoTaskMemFree(commonPrograms);
    wchar_t group[1024]{};
    DWORD bytes = sizeof(group);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, UninstallKey, L"Inno Setup: Icon Group",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, group, &bytes) != ERROR_SUCCESS)
        wcscpy_s(group, L"FaceLogin 3");
    if (std::wcslen(group) == 0)
        return;
    const std::filesystem::path groupPath(group);
    if (groupPath.has_root_path())
        throw std::runtime_error("deploy.shortcuts");
    folder /= groupPath;
    if (!std::filesystem::exists(folder))
        return;
    fl::installation::CheckDirectory(folder);
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    fl::Check(SUCCEEDED(initialized), "deploy.shortcuts");
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    for (const auto &[name, binary] :
         {std::pair{L"FaceLogin 3.lnk", L"FaceLoginConsole.exe"},
          std::pair{L"Recover Windows sign-in.lnk", L"FaceLoginDeploy.exe"}})
    {
        const auto file = folder / name;
        const auto attributes = GetFileAttributesW(file.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
            continue;
        if (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
            throw std::runtime_error("deploy.shortcuts");
        Microsoft::WRL::ComPtr<IShellLinkW> shortcut;
        fl::Check(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                            IID_PPV_ARGS(&shortcut))), "deploy.shortcuts");
        Microsoft::WRL::ComPtr<IPersistFile> persisted;
        fl::Check(SUCCEEDED(shortcut.As(&persisted)) && SUCCEEDED(persisted->Load(file.c_str(), STGM_READ)),
                  "deploy.shortcuts");
        wchar_t old[32768]{};
        fl::Check(SUCCEEDED(shortcut->GetPath(old, static_cast<int>(std::size(old)), nullptr, SLGP_RAWPATH)),
                  "deploy.shortcuts");
        if (!SamePath(old, previous / binary))
            continue;
        fl::Check(SUCCEEDED(shortcut->SetPath((target / binary).c_str())) &&
                      SUCCEEDED(shortcut->SetWorkingDirectory(target.c_str())) &&
                      SUCCEEDED(persisted->Save(file.c_str(), TRUE)), "deploy.shortcuts");
    }
}
int RepairPath(SC_HANDLE manager, const std::filesystem::path &candidate)
{
    const auto target = fl::installation::CheckDirectory(candidate);
    const auto previous = fl::installation::ReadInstallDir();
    const auto service = InstalledService(manager);
    const bool enabled = fl::installation::ProviderEnabled();
    const auto provider = fl::installation::ProviderRegistration();
    if (!fl::installation::CanRepairMove(previous, target, !fl::installation::RecordedLocationMissing(previous),
                                         service.command, enabled, provider) ||
        !fl::installation::MatchesRecordedPayload(target))
        throw std::runtime_error("deploy.installConflict");
    fl::installation::CheckDataPaths(target);
    auto id = fl::installation::ReadInstallValue(L"InstallId");
    const auto privateDir = target / L"data" / L"private";
    std::ifstream marker(privateDir / L"installation-id", std::ios::binary);
    std::string actual;
    std::getline(marker, actual);
    if (id.empty() || actual != fl::Utf8(id))
        throw std::runtime_error("deploy.installConflict");
    if (!std::filesystem::is_regular_file(privateDir / L"accounts.sqlite") ||
        std::filesystem::exists(UpgradeDirectory(target)))
        throw std::runtime_error("deploy.installConflict");

    Stop(manager, fl::ServiceName);
    bool providerUpdated = false;
    try
    {
        const auto temporaryType = service.startType == SERVICE_DISABLED ? SERVICE_DEMAND_START : service.startType;
        SetServiceImage(manager, BrokerCommand(target), temporaryType);
        Start(manager, fl::ServiceName);
        WaitForHealth(true);
        if (enabled)
        {
            SetProviderImage(target / L"FaceLoginCredentialProvider.dll");
            providerUpdated = true;
        }
        if (service.startType == SERVICE_DISABLED || (!service.running && !enabled && temporaryType == SERVICE_DEMAND_START))
        {
            Stop(manager, fl::ServiceName);
            SetServiceImage(manager, BrokerCommand(target), service.startType);
        }
        fl::installation::SetInstallDir(target);
    }
    catch (...)
    {
        auto failure = std::current_exception();
        try
        {
            Stop(manager, fl::ServiceName);
            SetServiceImage(manager, service.command, service.startType);
            if (providerUpdated)
                SetProviderImage(provider);
        }
        catch (...)
        {
            throw std::runtime_error("deployment.rollbackFailed");
        }
        std::rethrow_exception(failure);
    }
    try
    {
        RefreshInstalledLocation(target);
        for (const auto &name : OldUninstallers(target))
        {
            const auto executable = target / fl::Wide(name);
            for (const auto *extension : {L".exe", L".dat", L".msg"})
            {
                auto file = executable;
                file.replace_extension(extension);
                if (std::filesystem::exists(file))
                    std::filesystem::rename(file, file.wstring() + L".before-path-repair");
            }
        }
        RefreshShortcuts(previous, target);
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return fl::deployment::RepairShortcuts;
    }
    return 0;
}


void ImportOfflineArchive(const std::filesystem::path &source, const std::string &id)
{
    namespace fs = std::filesystem;
    if (id != "buffalo_l" && id != "antelopev2")
        throw std::runtime_error("model.unsupported");
    if (!fl::console::TrustedInstallation())
        throw std::runtime_error("deployment.installRequired");
    fl::installation::CheckInstalledFiles(fl::ExeDir());
    fl::installation::CheckDataPaths(fl::ExeDir());
    const auto pins = fl::ReadJson(fl::ExeDir() / L"notices" / L"model-packs.json");
    std::error_code sizeError;
    const auto size = fs::file_size(source, sizeError);
    if (sizeError || !size || size > 512ull * 1024 * 1024)
        throw std::runtime_error("model.archiveInvalid");
    GUID guid{};
    wchar_t name[40]{};
    fl::Check(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, name, ARRAYSIZE(name)), "model.importFailed");
    const auto root = fl::ModelDataDir();
    const auto scratch = root / name;
    fl::installation::CreateProtectedDirectory(scratch, false);
    struct Cleanup
    {
        fs::path path;
        ~Cleanup()
        {
            std::error_code error;
            fs::remove_all(path, error);
        }
    } cleanup{scratch};
    const auto archive = scratch / L"model.zip";
    {
        std::ifstream input(source, std::ios::binary);
        std::ofstream output(archive, std::ios::binary);
        std::vector<char> buffer(64 * 1024);
        uintmax_t remaining = size;
        while (remaining)
        {
            const auto count = static_cast<std::streamsize>(std::min<uintmax_t>(remaining, buffer.size()));
            if (!input.read(buffer.data(), count) || !output.write(buffer.data(), count))
                throw std::runtime_error("model.archiveInvalid");
            remaining -= count;
        }
        output.close();
        if (!output || input.peek() != EOF)
            throw std::runtime_error("model.archiveInvalid");
    }
    const auto digest = fl::Sha256(archive);
    bool matched = false;
    for (const auto &pin : pins)
        if (pin.at("bytes").get<uintmax_t>() == size && pin.at("sha256").get<std::string>() == digest)
        {
            if (pin.at("id") != id)
                throw std::runtime_error("model.wrongPack");
            matched = true;
            break;
        }
    if (!matched)
        throw std::runtime_error("model.archiveInvalid");

    // Only a known FaceLogin archive can reach the extractor, from an
    // administrator-owned copy that cannot be changed between check and use.
    wchar_t system[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system, ARRAYSIZE(system));
    fl::Check(length && length < ARRAYSIZE(system), "model.importFailed");
    const auto tar = fs::path(system) / L"tar.exe";
    const auto contents = scratch / L"contents";
    fl::installation::CreateProtectedDirectory(contents, false);
    auto command = L"\"" + tar.wstring() + L"\" -xf \"" + archive.wstring() + L"\" -C \"" +
                   contents.wstring() + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION child{};
    fl::Check(CreateProcessW(tar.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                             nullptr, scratch.c_str(), &startup, &child), "model.importFailed");
    fl::Handle process(child.hProcess), thread(child.hThread);
    DWORD result = 1;
    if (WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process.get(), &result) || result != 0)
        throw std::runtime_error("model.archiveInvalid");
    fl::setup::CopyModel(contents, root / id, id);
    std::error_code error;
    fs::remove_all(root / (id + ".setup-previous"), error);
}

struct DeploymentLock
{
    fl::Handle mutex;
    DeploymentLock()
    {
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        fl::Check(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)",
                                                                       SDDL_REVISION_1, &descriptor, nullptr),
                  "deploy.acl");
        SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
        mutex.reset(CreateMutexW(&attributes, FALSE, L"Global\\FaceLogin3.Deployment"));
        LocalFree(descriptor);
        fl::Check(static_cast<bool>(mutex), "deployment.busy");
        auto wait = WaitForSingleObject(mutex.get(), 0);
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
            throw std::runtime_error("deployment.busy");
    }
    ~DeploymentLock()
    {
        ReleaseMutex(mutex.get());
    }
};
} // namespace
int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc < 2)
        {
            std::cout
                << "FaceLoginDeploy deploy | install | enable | disable | recover | uninstall | health | "
                   "camera-test | import-model <directory>\n";
            return 2;
        }
        std::wstring command = argv[1];
        if (command == L"preview-test")
        {
            auto request = [](fl::Message type, const fl::Json &body) {
                auto response = fl::Body(fl::Call(type, body));
                if (!response.value("ok", false))
                    throw std::runtime_error(response.value("error", "preview.testFailed"));
                return response.at("data");
            };
            std::string token;
            try
            {
                for (int cycle = 0; cycle < 3; ++cycle)
                {
                    token = request(fl::Message::StartPreview, fl::Json::object()).at("token");
                    auto wrong = fl::Body(fl::Call(fl::Message::EnrollmentStatus, {{"token", "invalid"}}));
                    if (wrong.value("ok", true))
                        throw std::runtime_error("preview.tokenIsolation");
                    auto end = GetTickCount64() + 15000;
                    bool received = false;
                    while (GetTickCount64() < end)
                    {
                        auto frame = request(fl::Message::EnrollmentStatus, {{"token", token}});
                        if (frame.contains("embedding") || frame.contains("credential") ||
                            frame.contains("sid"))
                            throw std::runtime_error("preview.secretLeak");
                        if (frame.value("state", "") == "failed")
                            throw std::runtime_error(frame.value("status", "preview.failed"));
                        if (frame.contains("preview"))
                        {
                            received = true;
                            break;
                        }
                        Sleep(200);
                    }
                    if (!received)
                        throw std::runtime_error("preview.noFrames");
                    request(fl::Message::CaptureEnrollment, {{"token", token}});
                    request(fl::Message::CancelEnrollment, {{"token", token}});
                    auto stale = fl::Body(fl::Call(fl::Message::EnrollmentStatus, {{"token", token}}));
                    if (stale.value("ok", true))
                        throw std::runtime_error("preview.staleAccepted");
                    token.clear();
                }
                std::cout << fl::Json{{"cycles", 3},
                                      {"realPreview", true},
                                      {"wrongTokenRejected", true},
                                      {"cancelAfterCapture", true},
                                      {"staleTokenRejected", true},
                                      {"photographsSaved", false}}
                                 .dump(2)
                          << '\n';
                return 0;
            }
            catch (...)
            {
                if (!token.empty())
                    try
                    {
                        request(fl::Message::CancelEnrollment, {{"token", token}});
                    }
                    catch (...)
                    {
                    }
                throw;
            }
        }
        if (command == L"health" || command == L"camera-test")
        {
            auto response = fl::Body(
                fl::Call(fl::Message::Diagnostics, {{"validateCapture", command == L"camera-test"}}));
            std::cout << response.dump(2) << '\n';
            if (command == L"camera-test")
            {
                auto data = response.value("data", fl::Json::object());
                auto capture = data.value("capture", fl::Json::object());
                return response.value("ok", false) && capture.value("captured", false) &&
                               capture.value("mappingReadOnly", false) && !data.contains("cameraError")
                           ? 0
                           : 1;
            }
            return 0;
        }
        if (command == L"status")
        {
            std::cout << fl::console::DeploymentStatus().dump() << '\n';
            return 0;
        }
        if (command == L"verify-bundled-models")
        {
            auto root = argc == 3 ? std::filesystem::path(argv[2]) : fl::ExeDir() / L"bundled-models";
            if (argc > 3)
                return 2;
            std::cout << fl::VerifyBundledModels(root).dump() << '\n';
            return 0;
        }
        if (command == L"legacy-check")
        {
            Admin();
            return LegacyV2Installed() ? 28 : 0;
        }
        if (command == L"inspect-install")
        {
            if (argc != 5 && argc != 6)
                return 2;
            Admin();
            const auto diagnostic = [&](std::string_view code, const std::filesystem::path &path) {
                if (argc == 6)
                {
                    std::ofstream report(argv[5], std::ios::binary);
                    report << "\xEF\xBB\xBF" << code << "\r\n" << fl::Utf8(path.wstring()) << "\r\n";
                }
            };
            try
            {
                CheckInstallTargets(argv[2], argv[3]);
            }
            catch (const fl::installation::PathError &error)
            {
                diagnostic(fl::installation::IssueName(error.issue), error.path);
                throw;
            }
            catch (const std::exception &)
            {
                diagnostic("conflict", argv[2]);
                throw;
            }
            const auto check = fl::setup::CheckModel(argv[2], argv[3]);
            std::ofstream report(argv[4], std::ios::binary);
            report << check.id;
            report.close();
            if (!report)
                throw std::runtime_error("deploy.installRecord");
            return check.ready ? 0 : fl::deployment::ModelNotReady;
        }
        if (command == L"check-model-pack")
        {
            if (argc != 4)
                return 2;
            const auto manifest = fl::ModelManifest::Load(argv[2]);
            if (manifest.id != fl::Utf8(argv[3]))
                throw std::runtime_error("deploy.modelNotReady");
            return 0;
        }
        Admin();
        DeploymentLock operation;
        ServiceHandle manager(
            OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE));
        if (command == L"repair-path")
        {
            if (argc != 3)
                return 2;
            return RepairPath(manager.value, argv[2]);
        }
        if (command == L"prepare-install")
        {
            if (argc != 6)
                return 2;
            PrepareSetup(manager.value, argv[2], argv[3], argv[4], std::wstring_view(argv[5]) == L"full");
            return 0;
        }
        if (command == L"complete-install")
        {
            if (argc != 4)
                return 2;
            CompleteSetup(manager.value, argv[2], std::wstring_view(argv[3]) == L"full");
            return 0;
        }
        if (command == L"rollback-install")
        {
            if (argc != 3)
                return 2;
            RestoreSetup(manager.value, argv[2]);
            return 0;
        }
        if (command == L"prepare-upgrade" || command == L"resume-service")
        {
            SC_HANDLE raw = OpenServiceW(manager.value, fl::ServiceName, SERVICE_QUERY_STATUS);
            if (!raw)
            {
                if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST)
                    return 0;
                throw std::runtime_error("deploy.openService");
            }
            ServiceHandle service(raw);
            SERVICE_STATUS status{};
            fl::Check(QueryServiceStatus(raw, &status), "deploy.serviceStatus");
            if (command == L"resume-service")
            {
                Start(manager.value, fl::ServiceName);
                return 0;
            }
            bool wasRunning = status.dwCurrentState != SERVICE_STOPPED;
            Stop(manager.value, fl::ServiceName);
            return wasRunning ? 10 : 0;
        }
        if (command == L"install")
        {
            InstallService(manager.value);
            fl::installation::Record(fl::ExeDir(), L"3.0.0");
            std::cout << "Service installed. Use Console to enroll and enable face login.\n";
            return 0;
        }
        if (command == L"import-model-zip")
        {
            if (argc != 4)
                return 2;
            ImportOfflineArchive(argv[2], fl::Utf8(argv[3]));
            return 0;
        }
        if (command == L"import-model")
        {
            if (argc != 3)
                return 2;
            auto source = std::filesystem::weakly_canonical(argv[2]);
            auto manifest = fl::ModelManifest::Load(source);
            auto target = fl::ModelDataDir() / manifest.id;
            auto staging = fl::ModelDataDir() / (manifest.id + ".staging");
            if (std::filesystem::exists(staging))
                throw std::runtime_error("deploy.stagingExists");
            Secure(staging, true);
            try
            {
                for (auto &[role, item] : manifest.document.at("files").items())
                    std::filesystem::copy_file(source / item.at("name").get<std::string>(),
                                               staging / item.at("name").get<std::string>());
                std::filesystem::copy_file(source / "manifest.json", staging / "manifest.json");
                fl::ModelManifest::Load(staging);
                auto previous = target;
                previous += ".previous";
                if (std::filesystem::exists(previous))
                    throw std::runtime_error("deploy.previousExists");
                if (std::filesystem::exists(target))
                    std::filesystem::rename(target, previous);
                try
                {
                    std::filesystem::rename(staging, target);
                }
                catch (...)
                {
                    if (std::filesystem::exists(previous))
                        std::filesystem::rename(previous, target);
                    throw;
                }
            }
            catch (...)
            {
                std::error_code ec;
                std::filesystem::remove_all(staging, ec);
                throw;
            }
            std::cout << "Model imported: " << manifest.id << '\n';
            return 0;
        }
        if (command == L"deploy")
        {
            auto previous = fl::console::DeploymentStatus();
            auto legacy = LegacyState(manager.value);
            fl::deployment::Run({[&] { PrepareDeployment(manager.value); },
                                 [&] { Start(manager.value, fl::ServiceName); }, [] { WaitForHealth(); },
                                 [&] { BackupLegacy(manager.value); }, [] { Registration(true); },
                                 [] { Registration(false); }, [&] { RestoreLegacy(manager.value, legacy); }},
                                previous.value("enabled", false));
            return 0;
        }
        if (command == L"enable")
        {
            PrepareDeployment(manager.value);
            Start(manager.value, fl::ServiceName);
            auto health = fl::Body(fl::Call(fl::Message::Health, fl::Json::object()));
            if (!health.value("ok", false) || !health.at("data").value("modelReady", false))
                throw std::runtime_error("deploy.modelNotReady");
            BackupLegacy(manager.value);
            try
            {
                Registration(true);
            }
            catch (...)
            {
                RestoreLegacy(manager.value);
                throw;
            }
            return 0;
        }
        if (command == L"disable")
        {
            Registration(false);
            return 0;
        }
        if (command == L"recover")
        {
            Registration(false);
            Stop(manager.value, fl::ServiceName);
            RestoreLegacy(manager.value);
            return 0;
        }
        if (command == L"uninstall")
        {
            if (!fl::console::TrustedInstallation())
                throw std::runtime_error("deploy.installConflict");
            Registration(false);
            Stop(manager.value, fl::ServiceName);
            SC_HANDLE service = OpenServiceW(manager.value, fl::ServiceName, DELETE);
            if (service)
            {
                ServiceHandle handle(service);
                fl::Check(DeleteService(service), "deploy.deleteService");
            }
            RestoreLegacy(manager.value);
            fl::installation::ClearRecord(fl::ExeDir());
            return 0;
        }
        return 2;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return static_cast<int>(fl::deployment::ExitCode(e.what()));
    }
}
