#include "fl/protocol.hpp"
#include "fl/model.hpp"
#include "fl/identity.hpp"
#include "fl/deployment.hpp"
#include "fl/console_deployment.hpp"
#include <sddl.h>
#include <aclapi.h>
#include <iostream>
#include <shellapi.h>
#include <shlobj.h>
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
void Registration(bool enable)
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
    auto dll = fl::ExeDir() / L"FaceLoginCredentialProvider.dll";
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
void BackupLegacy(SC_HANDLE manager)
{
    auto backup = fl::DataDir() / "legacy-registration.hiv";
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
    auto statePath = fl::DataDir() / "legacy-state.json";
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
    auto path = fl::DataDir() / "legacy-state.json";
    if (!snapshot && !std::filesystem::exists(path))
        return;
    auto state = snapshot ? *snapshot : fl::ReadJson(path);
    if (state.value("provider", false) && !ExistsKey(LegacyProvider))
    {
        auto backup = fl::DataDir() / "legacy-registration.hiv";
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
    PWSTR knownPath = nullptr;
    fl::Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &knownPath)),
              "deploy.programFiles");
    auto programFiles = std::filesystem::weakly_canonical(knownPath);
    CoTaskMemFree(knownPath);
    auto directory = std::filesystem::weakly_canonical(fl::ExeDir());
    if (directory.parent_path() != programFiles)
        throw std::runtime_error("deploy.untrustedInstallDirectory");
    Secure(directory, true);
    Secure(fl::DataDir(), false);
    Secure(fl::DataDir() / "logs", false);
    Secure(fl::DataDir() / "models", true);
    for (const auto &model : {"buffalo_l", "antelopev2"})
    {
        auto path = fl::DataDir() / "models" / model;
        if (std::filesystem::exists(path))
            Secure(path, true);
    }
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
void WaitForHealth()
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
            if (!health.at("data").value("modelReady", false))
                throw std::runtime_error("deploy.modelNotReady");
            return;
        }
        Sleep(250);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error("deployment.healthFailed");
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
        Admin();
        DeploymentLock operation;
        ServiceHandle manager(
            OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE));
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
            std::cout << "Service installed. Use Console to enroll and enable face login.\n";
            return 0;
        }
        if (command == L"import-model")
        {
            if (argc != 3)
                return 2;
            auto source = std::filesystem::weakly_canonical(argv[2]);
            auto manifest = fl::ModelManifest::Load(source);
            auto target = fl::DataDir() / "models" / manifest.id;
            auto staging = fl::DataDir() / "models" / (manifest.id + ".staging");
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
                                 [&] { Start(manager.value, fl::ServiceName); }, WaitForHealth,
                                 [&] { BackupLegacy(manager.value); }, [] { Registration(true); },
                                 [] { Registration(false); }, [&] { RestoreLegacy(manager.value, legacy); }},
                                previous.value("enabled", false));
            return 0;
        }
        if (command == L"enable")
        {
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
            Registration(false);
            Stop(manager.value, fl::ServiceName);
            SC_HANDLE service = OpenServiceW(manager.value, fl::ServiceName, DELETE);
            if (service)
            {
                ServiceHandle handle(service);
                fl::Check(DeleteService(service), "deploy.deleteService");
            }
            RestoreLegacy(manager.value);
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
