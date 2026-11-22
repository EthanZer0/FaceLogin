#include "fl/protocol.hpp"
#include "fl/storage.hpp"
#include "fl/console_layout.hpp"
#include "fl/console_recovery.hpp"
#include "fl/console_deployment.hpp"
#include "fl/deployment.hpp"
#include "fl/credentials.hpp"
#include "window_shadow.hpp"
#include <wrl.h>
#include <WebView2.h>
#include <wincred.h>
#include <shellapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <wtsapi32.h>
#include <thread>
#include <mutex>
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
namespace
{
HWND window = nullptr;
fl::console::WindowShadow windowShadow;
ComPtr<ICoreWebView2Controller> controller;
ComPtr<ICoreWebView2> view;
std::atomic_bool busy = false;
std::thread work;
std::thread snapshotWork;
bool snapshotBusy = false;
bool closing = false;
bool settingsOnly = false;
bool setupMode = false;
bool customTitleBarAvailable = false;
bool customTitleBar = false;
bool fitOnRestore = false;
bool startupShown = false;
int startupShow = SW_SHOWNORMAL;
constexpr UINT_PTR StartupTimer = 1;
constexpr UINT StartupTimeoutMs = 5000;
constexpr COREWEBVIEW2_COLOR StartupBackground{255, 244, 247, 246};
std::string previewToken;
fl::Handle maintenanceProcess;
std::string maintenanceAction;
RECT ConsoleBounds(HMONITOR target, UINT dpi, std::optional<POINT> origin = std::nullopt)
{
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(target, &monitor);
    return fl::console::WindowBounds(monitor.rcWork, dpi, fl::console::WindowFrame(dpi, customTitleBar), origin);
}
bool FitWindow(HWND h, UINT dpi, const RECT *suggested = nullptr, UINT flags = 0)
{
    RECT current{};
    GetWindowRect(h, &current);
    const RECT &anchor = suggested ? *suggested : current;
    const auto origin = startupShown || suggested ? std::optional{POINT{anchor.left, anchor.top}} : std::nullopt;
    RECT bounds = ConsoleBounds(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), dpi, origin);
    return SetWindowPos(h, nullptr, bounds.left, bounds.top, bounds.right-bounds.left, bounds.bottom-bounds.top,
                        SWP_NOZORDER | SWP_NOACTIVATE | flags) != FALSE;
}
void UpdateWindowClip(HWND h)
{
    static SIZE previous{};
    static UINT previousDpi = 0;
    static bool clipped = false;
    static bool updating = false;
    if (updating || IsIconic(h))
        return;
    if (!customTitleBar)
    {
        if (clipped)
        {
            updating = true;
            if (SetWindowRgn(h, nullptr, TRUE))
                clipped = false;
            updating = false;
        }
        return;
    }
    RECT bounds{};
    if (!GetWindowRect(h, &bounds))
        return;
    const SIZE size{bounds.right - bounds.left, bounds.bottom - bounds.top};
    const UINT dpi = GetDpiForWindow(h);
    if (clipped && size.cx == previous.cx && size.cy == previous.cy && dpi == previousDpi)
        return;
    const auto region = fl::console::RoundedWindowRegion(size, dpi);
    if (!region)
        return;
    updating = true;
    const bool applied = SetWindowRgn(h, region, TRUE) != 0;
    updating = false;
    if (!applied)
    {
        DeleteObject(region);
        return;
    }
    // Windows owns the region after SetWindowRgn succeeds.
    previous = size;
    previousDpi = dpi;
    clipped = true;
}
void UpdateWindowMaterial()
{
    const DWORD policy = DWMNCRP_ENABLED;
    DwmSetWindowAttribute(window, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));
    const MARGINS margins{};
    DwmExtendFrameIntoClientArea(window, &margins);
    const DWORD corner = customTitleBar ? DWMWCP_ROUNDSMALL : DWMWCP_DEFAULT;
    const DWORD border = customTitleBar ? DWMWA_COLOR_NONE : DWMWA_COLOR_DEFAULT;
    DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border, sizeof(border));
    UpdateWindowClip(window);
    windowShadow.Sync(window, customTitleBar);
}
bool SetCustomTitleBar(bool enabled)
{
    if (customTitleBar == enabled)
        return true;
    const bool minimized = IsIconic(window);
    customTitleBar = enabled;
    const bool applied = minimized
                             ? SetWindowPos(window, nullptr, 0, 0, 0, 0,
                                            SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE |
                                                SWP_NOZORDER | SWP_NOACTIVATE) != FALSE
                             : FitWindow(window, GetDpiForWindow(window), nullptr, SWP_FRAMECHANGED);
    if (!applied)
    {
        customTitleBar = !enabled;
        return false;
    }
    fitOnRestore = minimized;
    UpdateWindowMaterial();
    return true;
}
void SyncWebView(HWND h)
{
    if (!controller)
        return;
    RECT bounds{};
    if (GetClientRect(h, &bounds))
        controller->put_Bounds(bounds);
    const bool visible = IsWindowVisible(h) && !IsIconic(h);
    controller->put_IsVisible(visible ? TRUE : FALSE);
    if (view && startupShown)
        view->PostWebMessageAsJson(visible
            ? L"{\"event\":\"consoleVisibility\",\"visible\":true}"
            : L"{\"event\":\"consoleVisibility\",\"visible\":false}");
}
void ShowStartupWindow()
{
    if (startupShown || closing)
        return;
    startupShown = true;
    KillTimer(window, StartupTimer);
    // A controller created under a hidden HWND stays hidden until told to render.
    if (controller && startupShow == SW_SHOWNORMAL)
        controller->put_IsVisible(TRUE);
    ShowWindow(window, startupShow);
    SyncWebView(window);
}
std::vector<BYTE> CredentialPrefill(ULONG &package)
{
    try
    {
        HANDLE raw = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw))
            return {};
        fl::Handle token(raw);
        auto username = fl::Wide(fl::ResolveToken(token.get()).qualified);
        if (username.empty())
            return {};

        wchar_t emptyPassword[] = L"";
        DWORD size = 0;
        constexpr DWORD flags = CRED_PACK_GENERIC_CREDENTIALS;
        CredPackAuthenticationBufferW(flags, username.data(), emptyPassword, nullptr, &size);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !size)
            return {};
        std::vector<BYTE> prefill(size);
        if (!CredPackAuthenticationBufferW(flags, username.data(), emptyPassword, prefill.data(), &size))
            return {};
        fl::CredentialApis api;
        package = api.Negotiate();
        prefill.resize(size);
        return prefill;
    }
    catch (const std::exception &)
    {
        // Prefill is optional when Windows cannot resolve or pack the account.
        return {};
    }
}
fl::Json CredentialDialog()
{
    CREDUI_INFOW info{};
    info.cbSize = sizeof(info);
    info.hwndParent = window;
    auto title = fl::Wide(fl::Locale("app.title")), message = fl::Wide(fl::Locale("credential.prompt"));
    info.pszCaptionText = title.c_str();
    info.pszMessageText = message.c_str();
    ULONG package = 0;
    LPVOID buffer = nullptr;
    ULONG length = 0;
    BOOL save = FALSE;
    auto prefill = CredentialPrefill(package);
    const DWORD error = CredUIPromptForWindowsCredentialsW(
        &info, 0, &package, prefill.empty() ? nullptr : prefill.data(), static_cast<ULONG>(prefill.size()),
        &buffer, &length, &save, CREDUIWIN_GENERIC);
    fl::Wipe(prefill);
    if (error)
        throw std::runtime_error("credential.cancelled");
    DWORD u = 0, d = 0, p = 0;
    CredUnPackAuthenticationBufferW(0, buffer, length, nullptr, &u, nullptr, &d, nullptr, &p);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        SecureZeroMemory(buffer, length);
        CoTaskMemFree(buffer);
        throw std::runtime_error("credential.unpack");
    }
    std::vector<wchar_t> user(u), domain(d ? d : 1), password(p);
    BOOL ok = CredUnPackAuthenticationBufferW(0, buffer, length, user.data(), &u, domain.data(), &d,
                                              password.data(), &p);
    SecureZeroMemory(buffer, length);
    CoTaskMemFree(buffer);
    if (!ok)
    {
        fl::Wipe(password);
        throw std::runtime_error("credential.unpack");
    }
    struct PasswordWiper
    {
        std::vector<wchar_t> &buffer;
        ~PasswordWiper()
        {
            fl::Wipe(buffer);
        }
    } wipe{password};
    auto encrypted = fl::ProtectBytes(
        {reinterpret_cast<const BYTE *>(password.data()), (wcslen(password.data()) + 1) * sizeof(wchar_t)});
    fl::Wipe(password);
    return {{"credential", encrypted}};
}
void Respond(fl::Json *result)
{
    if (view)
    {
        auto text = fl::Wide(result->dump());
        view->PostWebMessageAsJson(text.c_str());
    }
    if (result->value("ok", false))
    {
        if (result->value("action", "") == "previewStart")
            previewToken = result->at("data").value("token", "");
        if (result->value("action", "") == "previewCancel" || result->value("action", "") == "commit")
            previewToken.clear();
    }
    delete result;
    busy = false;
    if (closing) PostMessageW(window, WM_CLOSE, 0, 0);
}
void HandleDiagnosticsSnapshot(HWND target, int id)
{
    if (snapshotBusy)
    {
        auto reply = fl::Json{{"id", id}, {"ok", false}, {"error", "console.busy"}};
        view->PostWebMessageAsJson(fl::Wide(reply.dump()).c_str());
        return;
    }
    if (snapshotWork.joinable())
        snapshotWork.join();
    snapshotWork = std::thread([target, id] {
        auto reply = std::make_unique<fl::Json>(fl::Json{{"id", id}, {"ok", true},
                                                       {"data", fl::Json::object()}});
        auto &data = reply->at("data");
        try
        {
            data["deployment"] = fl::console::DeploymentStatus();
        }
        catch (const std::exception &)
        {
            // Broker diagnostics are still useful when SCM status is unavailable.
        }
        try
        {
            auto result = fl::Body(fl::Call(fl::Message::DiagnosticsSnapshot, fl::Json::object(), 0, 2000));
            if (!result.value("ok", false))
                throw std::runtime_error(result.value("error", std::string("request.failed")));
            data["diagnostic"] = std::move(result.at("data"));
        }
        catch (const std::exception &)
        {
            // Return deployment status even if the Broker cannot answer.
        }
        if (PostMessageW(target, WM_APP + 3, 0, reinterpret_cast<LPARAM>(reply.get())))
            reply.release();
    });
    snapshotBusy = true;
}
void HandleMessage(const fl::Json &request)
{
    if (closing)
        return;
    const auto action = request.value("action", "");
    if (action == "windowChromeReady")
    {
        // Choose the frame before the first show. A late response after the
        // startup timeout keeps the visible window in its fallback frame.
        if (!startupShown && customTitleBarAvailable)
            SetCustomTitleBar(true);
        const auto reply = fl::Json{{"id", request.value("id", 0)}, {"ok", true},
                                    {"data", {{"enabled", customTitleBar}}}};
        view->PostWebMessageAsJson(fl::Wide(reply.dump()).c_str());
        ShowStartupWindow();
        return;
    }
    if (action == "windowMinimize" || action == "windowClose")
    {
        // Window controls are independent of in-flight management requests.
        if (customTitleBar)
        {
            if (action == "windowClose")
                PostMessageW(window, WM_CLOSE, 0, 0);
            else
                PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        }
        return;
    }
    if (action == "diagnosticsSnapshot")
    {
        HandleDiagnosticsSnapshot(window, request.value("id", 0));
        return;
    }
    if (busy.exchange(true))
    {
        auto result = fl::Json{{"id", request.value("id", 0)}, {"ok", false}, {"error", "console.busy"}};
        auto text = fl::Wide(result.dump());
        view->PostWebMessageAsJson(text.c_str());
        return;
    }
    if (work.joinable())
        work.join();
    fl::Json body = request.value("body", fl::Json::object());
    try
    {
        if (settingsOnly && (action == "previewStart" || action == "capture" || action == "commit" ||
                             action == "password" || action == "delete" || action == "rename"))
            throw std::runtime_error("ipc.denied");
        if (action == "info")
        {
            HANDLE token = nullptr;
            TOKEN_ELEVATION elevation{};
            DWORD size = 0;
            if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            {
                GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
                CloseHandle(token);
            }
            Respond(new fl::Json{{"id", request.value("id", 0)}, {"ok", true},
                                  {"data", {{"version", "3.0.0-dev"}, {"admin", elevation.TokenIsElevated != 0},
                                            {"customTitleBar", startupShown ? customTitleBar : customTitleBarAvailable}}}});
            return;
        }
        if (action == "openProject")
        {
            SHELLEXECUTEINFOW launch{sizeof(launch)};
            launch.hwnd = window;
            launch.fMask = SEE_MASK_FLAG_NO_UI;
            launch.lpVerb = L"open";
            launch.lpFile = L"https://github.com/EthanZer0/FaceLogin";
            launch.nShow = SW_SHOWNORMAL;
            fl::Check(ShellExecuteExW(&launch), "about.projectOpenFailed");
            Respond(new fl::Json{{"id", request.value("id", 0)}, {"ok", true}});
            return;
        }
        if ((action == "recover"||action=="deploy") && !fl::console::ConfirmedRecovery(body))
            throw std::runtime_error("ipc.denied");
        if (action == "commit" || action == "password")
        {
            auto secret = CredentialDialog();
            body["credential"] = secret.at("credential");
        }
        if (action == "importModel")
        {
            ComPtr<IFileOpenDialog> picker;
            fl::Check(SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(&picker))), "model.importFailed");
            const auto model = body.value("model", std::string{});
            if (!model.empty())
            {
                if ((model != "buffalo_l" && model != "antelopev2") || !fl::console::TrustedInstallation())
                    throw std::runtime_error("model.importFailed");
                const COMDLG_FILTERSPEC filter{L"FaceLogin model package (*.zip)", L"*.zip"};
                picker->SetFileTypes(1, &filter);
                picker->SetOptions(FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
            }
            else
                picker->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
            auto title = fl::Wide(fl::Locale("ui.importModel"));
            picker->SetTitle(title.c_str());
            if (FAILED(picker->Show(window))) throw std::runtime_error("model.importCancelled");
            ComPtr<IShellItem> selected;
            fl::Check(SUCCEEDED(picker->GetResult(&selected)), "model.importFailed");
            PWSTR directory = nullptr;
            fl::Check(SUCCEEDED(selected->GetDisplayName(SIGDN_FILESYSPATH, &directory)), "model.importFailed");
            body["directory"] = fl::Utf8(directory);
            CoTaskMemFree(directory);
        }
        if (action == "admin")
        {
            SHELLEXECUTEINFOW info{sizeof(info)};
            info.lpVerb = L"runas";
            auto exe = fl::ExeDir() / L"FaceLoginConsole.exe";
            info.lpFile = exe.c_str();
            info.lpParameters = L"--settings";
            info.nShow = SW_SHOW;
            fl::Check(ShellExecuteExW(&info), "console.elevate");
            auto *r =
                new fl::Json{{"id", request.value("id", 0)}, {"ok", true}, {"data", fl::Json::object()}};
            Respond(r);
            return;
        }
    }
    catch (const std::exception &e)
    {
        Respond(new fl::Json{{"id", request.value("id", 0)}, {"ok", false}, {"error", e.what()}});
        return;
    }
    work = std::thread([request, action, body = std::move(body)] {
        auto *r = new fl::Json;
        (*r)["id"] = request.value("id", 0);
        (*r)["action"] = action;
        try
        {
            if (action == "deploymentStatus")
            {
                auto status = fl::console::DeploymentStatus();
                bool pending =
                    maintenanceProcess && WaitForSingleObject(maintenanceProcess.get(), 0) == WAIT_TIMEOUT;
                if (!pending)
                    maintenanceProcess.reset();
                status["operationPending"] = pending;
                status["operation"] = maintenanceAction;
                (*r)["ok"] = true;
                (*r)["data"] = std::move(status);
                if (!PostMessageW(window, WM_APP + 1, 0, reinterpret_cast<LPARAM>(r)))
                    delete r;
                return;
            }
            if (action == "recover" || action == "deploy")
            {
                if (maintenanceProcess && WaitForSingleObject(maintenanceProcess.get(), 0) == WAIT_TIMEOUT)
                    throw std::runtime_error("deployment.busy");
                maintenanceProcess.reset();
                if (action == "deploy" && body.value("afterEnrollment", false))
                {
                    if (settingsOnly || !fl::console::TrustedInstallation())
                        throw std::runtime_error("deployment.installRequired");
                    // Check the originating Windows account before elevation, so
                    // an administrator credential prompt cannot change the lookup.
                    auto result = fl::Body(fl::Call(fl::Message::ListFaces, fl::Json::object(), 0, 5000));
                    if (!result.value("ok", false))
                        throw std::runtime_error(result.value("error", "deployment.serviceFailed"));
                    if (!fl::deployment::HasCompatibleEnrollment(result.at("data")))
                        throw std::runtime_error("setup.profileRequired");
                }
                // The frontend cannot supply an executable path or command arguments.
                auto exe = fl::ExeDir() / L"FaceLoginDeploy.exe";
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                SHELLEXECUTEINFOW process{sizeof(process)};
                process.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
                process.hwnd = window;
                process.lpVerb = L"runas";
                process.lpFile = exe.c_str();
                process.lpParameters = action == "deploy" ? L"deploy" : fl::console::RecoveryParameters;
                process.nShow = SW_HIDE;
                BOOL launched = ShellExecuteExW(&process);
                DWORD launchError = launched ? ERROR_SUCCESS : GetLastError();
                CoUninitialize();
                fl::Handle handle(process.hProcess);
                DWORD waitResult = WAIT_FAILED, exitCode = 1;
                if (launched && handle)
                {
                    waitResult = WaitForSingleObject(handle.get(), 120000);
                    if (waitResult == WAIT_OBJECT_0 && !GetExitCodeProcess(handle.get(), &exitCode))
                        waitResult = WAIT_FAILED;
                }
                auto failure =
                    action == "deploy"
                        ? fl::deployment::Error(launched != FALSE, launchError, waitResult, exitCode)
                        : fl::console::RecoveryError(launched != FALSE, launchError, waitResult, exitCode);
                if (waitResult == WAIT_TIMEOUT || (waitResult == WAIT_FAILED && handle))
                {
                    maintenanceProcess = std::move(handle);
                    maintenanceAction = action;
                }
                if (failure)
                    throw std::runtime_error(failure);
                (*r)["ok"] = true;
                (*r)["data"] = {{action == "deploy" ? "deployed" : "recovered", true}};
                if (!PostMessageW(window, WM_APP + 1, 0, reinterpret_cast<LPARAM>(r)))
                    delete r;
                return;
            }
            if (action == "importModel")
            {
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                auto exe = fl::ExeDir() / L"FaceLoginDeploy.exe";
                auto args = L"import-model \"" + fl::Wide(body.at("directory").get<std::string>()) + L"\"";
                const auto model = body.value("model", std::string{});
                if (!model.empty())
                    args = L"import-model-zip \"" + fl::Wide(body.at("directory").get<std::string>()) + L"\" " + fl::Wide(model);
                SHELLEXECUTEINFOW process{sizeof(process)};
                process.fMask = SEE_MASK_NOCLOSEPROCESS;
                process.hwnd = window;
                process.lpVerb = L"runas";
                process.lpFile = exe.c_str();
                process.lpParameters = args.c_str();
                process.nShow = SW_HIDE;
                BOOL launched = ShellExecuteExW(&process);
                const auto launchError = launched ? ERROR_SUCCESS : GetLastError();
                CoUninitialize();
                if (launchError == ERROR_CANCELLED)
                    throw std::runtime_error("model.importCancelled");
                if (!launched || !process.hProcess)
                    throw std::runtime_error("model.importFailed");
                fl::Handle handle(process.hProcess);
                WaitForSingleObject(handle.get(), INFINITE);
                DWORD code = 1;
                GetExitCodeProcess(handle.get(), &code);
                if (code) throw std::runtime_error(code == 28 ? "model.wrongPack" : code == 29 ? "model.archiveInvalid" : "model.importFailed");
                (*r)["ok"] = true;
                (*r)["data"] = {{"saved", true}};
                if (!PostMessageW(window, WM_APP + 1, 0, reinterpret_cast<LPARAM>(r))) delete r;
                return;
            }
            fl::Message type = action == "health"        ? fl::Message::Health
                               : action == "faces"       ? fl::Message::ListFaces
                               : action == "previewStart" ? fl::Message::StartPreview
                               : action == "previewPoll" ? fl::Message::EnrollmentStatus
                               : action == "previewCapture" ? fl::Message::CaptureEnrollment
                               : action == "previewCancel" ? fl::Message::CancelEnrollment
                               : action == "cameras" ? fl::Message::ListCameras
                               : action == "rename" ? fl::Message::RenameFace
                               : action == "capture"     ? fl::Message::BeginEnrollment
                               : action == "commit"      ? fl::Message::CommitEnrollment
                               : action == "delete"      ? fl::Message::DeleteFace
                               : action == "settings"    ? fl::Message::Settings
                               : action == "activate"    ? fl::Message::ActivateModel
                               : action == "modelCatalog" ? fl::Message::ModelCatalog
                               : action == "password"    ? fl::Message::UpdatePassword
                               : action == "diagnostics" ? fl::Message::Diagnostics
                                                         : throw std::runtime_error("console.action");
            auto response = fl::Call(type, body, 0, 30000);
            auto result = fl::Body(response);
            (*r)["ok"] = result.value("ok", false);
            if (result.contains("data"))
                (*r)["data"] = result["data"];
            if (result.contains("error"))
                (*r)["error"] = result["error"];
        }
        catch (const std::exception &e)
        {
            (*r)["ok"] = false;
            (*r)["error"] = e.what();
        }
        if (!PostMessageW(window, WM_APP + 1, 0, reinterpret_cast<LPARAM>(r)))
            delete r;
    });
}
LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_WINDOWPOSCHANGED || msg == WM_ACTIVATE)
    {
        const auto result = DefWindowProcW(h, msg, w, l);
        if (msg == WM_WINDOWPOSCHANGED)
            UpdateWindowClip(h);
        windowShadow.Sync(h, customTitleBar);
        return result;
    }
    if (msg == WM_DWMCOMPOSITIONCHANGED)
    {
        UpdateWindowMaterial();
        return 0;
    }
    if (msg == WM_TIMER && w == StartupTimer)
    {
        ShowStartupWindow();
        return 0;
    }
    if (msg == WM_NCCALCSIZE && customTitleBar)
        return 0;
    if (msg == WM_DPICHANGED)
    {
        auto rect = reinterpret_cast<RECT *>(l);
        if (IsIconic(h))
            fitOnRestore = true;
        else
            FitWindow(h, LOWORD(w), rect);
        return 0;
    }
    if (msg == WM_DISPLAYCHANGE || (msg == WM_SETTINGCHANGE && w == SPI_SETWORKAREA))
    {
        if (IsIconic(h))
            fitOnRestore = true;
        else
            FitWindow(h, GetDpiForWindow(h));
        return 0;
    }
    if (msg == WM_NCLBUTTONDBLCLK && w == HTCAPTION) return 0;
    if (msg == WM_SYSCOMMAND && ((w & 0xfff0) == SC_SIZE || (w & 0xfff0) == SC_MAXIMIZE)) return 0;
    if (msg == WM_MOVE && controller)
        controller->NotifyParentWindowPositionChanged();
    if (msg == WM_SIZE && controller)
    {
        if (w == SIZE_RESTORED && std::exchange(fitOnRestore, false))
            FitWindow(h, GetDpiForWindow(h));
        SyncWebView(h);
    }
    if (msg == WM_APP + 3)
    {
        std::unique_ptr<fl::Json> reply(reinterpret_cast<fl::Json *>(l));
        snapshotBusy = false;
        if (view && !closing)
            view->PostWebMessageAsJson(fl::Wide(reply->dump()).c_str());
        if (closing)
            PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    }
    if (msg == WM_APP + 1)
    {
        Respond(reinterpret_cast<fl::Json *>(l));
        return 0;
    }
    if (msg == WM_GETMINMAXINFO)
    {
        auto limits = reinterpret_cast<MINMAXINFO *>(l);
        RECT bounds = ConsoleBounds(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), GetDpiForWindow(h));
        limits->ptMinTrackSize = limits->ptMaxTrackSize = {bounds.right-bounds.left, bounds.bottom-bounds.top};
        return 0;
    }
    if (msg == WM_CLOSE)
    {
        closing = true;
        if (busy || snapshotBusy) return 0;
        if (!previewToken.empty())
        {
            if (work.joinable()) work.join();
            busy = true;
            auto token = std::exchange(previewToken, "");
            work = std::thread([token] {
                try { fl::Call(fl::Message::CancelEnrollment, {{"token", token}}, 0, 5000); }
                catch (...) {}
                PostMessageW(window, WM_APP + 2, 0, 0);
            });
            return 0;
        }
        DestroyWindow(h);
        return 0;
    }
    if (msg == WM_APP + 2)
    {
        busy = false;
        DestroyWindow(h);
        return 0;
    }
    if (msg == WM_WTSSESSION_CHANGE && w == WTS_SESSION_LOCK)
    {
        if (view) view->PostWebMessageAsJson(L"{\"event\":\"sessionInvalidated\"}");
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        windowShadow.Destroy();
        closing = true;
        KillTimer(h, StartupTimer);
        WTSUnRegisterSessionNotification(h);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}
} // namespace

bool CheckStartupLocation()
{
    namespace install = fl::installation;
    const auto current = fl::ExeDir();
    const auto previous = install::ReadInstallDir();
    if (previous.empty())
        return true;
    const bool sameDirectory = install::SamePath(current, previous);
    std::error_code error;
    if (!sameDirectory && !std::filesystem::is_directory(current / L"data" / L"webview", error))
        return true;

    const auto broker = install::BrokerRegistration();
    const auto enabled = install::ProviderEnabled();
    const auto provider = install::ProviderRegistration();
    if (sameDirectory && install::RegistrationMatches(current, broker, enabled, provider))
        return true;

    bool canRepair = false;
    bool unsafeLocation = false;
    if (install::CanRepairMove(previous, current, !install::RecordedLocationMissing(previous), broker, enabled, provider))
    {
        try
        {
            canRepair = install::MatchesRecordedPayload(current);
        }
        catch (const install::PathError &)
        {
            unsafeLocation = true;
        }
    }
    const auto title = fl::Wide(fl::Locale("repair.pathTitle"));
    const auto locations = fl::Wide(fl::Locale("repair.oldPath")) + L"\n" + previous.wstring() + L"\n\n" +
                           fl::Wide(fl::Locale("repair.currentPath")) + L"\n" + current.wstring() + L"\n\n";
    auto message = locations + fl::Wide(fl::Locale(canRepair ? "repair.pathPrompt" :
                                                        unsafeLocation ? "repair.pathUnsafe" : "repair.useInstaller"));
    if (!canRepair)
    {
        MessageBoxW(nullptr, message.c_str(), title.c_str(), MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
        return sameDirectory;
    }
    const auto action = fl::Wide(fl::Locale("repair.pathAction"));
    const auto cancel = fl::Wide(fl::Locale("action.cancel"));
    const TASKDIALOG_BUTTON buttons[]{{101, action.c_str()}, {IDCANCEL, cancel.c_str()}};
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    dialog.pszWindowTitle = title.c_str();
    dialog.pszMainInstruction = title.c_str();
    dialog.pszContent = message.c_str();
    dialog.cButtons = static_cast<UINT>(std::size(buttons));
    dialog.pButtons = buttons;
    dialog.nDefaultButton = IDCANCEL;
    int button = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&dialog, &button, nullptr, nullptr)) || button != 101)
        return false;

    // Revalidate before elevation. The helper independently checks the HKLM
    // fingerprints, protected destination and original Windows registrations.
    if (!install::MatchesRecordedPayload(current))
        return false;
    const auto helper = current / L"FaceLoginDeploy.exe";
    const auto parameters = L"repair-path \"" + current.wstring() + L"\"";
    SHELLEXECUTEINFOW launch{sizeof(launch)};
    launch.fMask = SEE_MASK_NOCLOSEPROCESS;
    launch.lpVerb = L"runas";
    launch.lpFile = helper.c_str();
    launch.lpParameters = parameters.c_str();
    launch.lpDirectory = current.c_str();
    launch.nShow = SW_HIDE;
    if (!ShellExecuteExW(&launch))
    {
        if (GetLastError() != ERROR_CANCELLED)
            MessageBoxW(nullptr, fl::Wide(fl::Locale("repair.pathFailed")).c_str(), title.c_str(), MB_OK | MB_ICONERROR);
        return false;
    }
    fl::Handle process(launch.hProcess);
    DWORD exit = ~0u;
    if (WaitForSingleObject(process.get(), 65000) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.get(), &exit);
    if (exit == 0 || exit == fl::deployment::RepairShortcuts)
    {
        MessageBoxW(nullptr, fl::Wide(fl::Locale(exit == 0 ? "repair.pathDone" : "repair.pathShortcuts")).c_str(),
                    title.c_str(), MB_OK | MB_ICONINFORMATION);
        return true;
    }
    MessageBoxW(nullptr, fl::Wide(fl::Locale("repair.pathFailed")).c_str(), title.c_str(), MB_OK | MB_ICONERROR);
    return false;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int show)
{
    const std::wstring_view mode = commandLine ? commandLine : L"";
    settingsOnly = mode == L"--settings";
    setupMode = mode == L"--setup";
    try
    {
        if (!CheckStartupLocation())
            return 1;
    }
    catch (const std::exception &)
    {
        MessageBoxW(nullptr, fl::Wide(fl::Locale("repair.useInstaller")).c_str(),
                    fl::Wide(fl::Locale("repair.pathTitle")).c_str(), MB_OK | MB_ICONWARNING);
        if (!fl::console::TrustedInstallation())
            return 1;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"FaceLogin3.Console";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.hbrBackground = CreateSolidBrush(RGB(StartupBackground.R, StartupBackground.G, StartupBackground.B));
    if (!RegisterClassW(&wc))
    {
        DeleteObject(wc.hbrBackground);
        CoUninitialize();
        return 1;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    UINT dpi = GetDpiForSystem();
    UINT dpiY = dpi;
    // Resolve the target monitor before creating the window; WM_DPICHANGED handles later moves.
    HMODULE scaling = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (scaling)
    {
        using MonitorDpi = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
        auto getDpi = reinterpret_cast<MonitorDpi>(GetProcAddress(scaling, "GetDpiForMonitor"));
        if (getDpi) getDpi(monitor, 0, &dpi, &dpiY);
        FreeLibrary(scaling);
    }
    RECT initial = ConsoleBounds(monitor, dpi);
    window = CreateWindowExW(0, wc.lpszClassName, L"FaceLogin 3", fl::console::WindowStyle, initial.left,
                             initial.top, initial.right-initial.left, initial.bottom-initial.top,
                             nullptr, nullptr, instance, nullptr);
    if (!window)
    {
        UnregisterClassW(wc.lpszClassName, instance);
        CoUninitialize();
        return 1;
    }
    WTSRegisterSessionNotification(window, NOTIFY_FOR_THIS_SESSION);
    startupShow = show == SW_SHOWMINIMIZED || show == SW_SHOWMINNOACTIVE ? show : SW_SHOWNORMAL;
    FitWindow(window, GetDpiForWindow(window));
    std::filesystem::path data;
    try
    {
        data = fl::installation::ConsoleProfile();
    }
    catch (const std::exception &)
    {
        MessageBoxW(window, L"Unable to open the FaceLogin Console data directory.", L"FaceLogin", MB_ICONERROR);
        DestroyWindow(window);
        return 1;
    }
    if (!SetTimer(window, StartupTimer, StartupTimeoutMs, nullptr))
        ShowStartupWindow();
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, data.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([](HRESULT result,
                                                                                ICoreWebView2Environment *env)
                                                                                 -> HRESULT {
            if (closing)
                return S_OK;
            if (FAILED(result) || !env)
            {
                MessageBoxW(window, L"WebView2 Runtime is required.", L"FaceLogin", MB_ICONERROR);
                DestroyWindow(window);
                return S_OK;
            }
            return env->CreateCoreWebView2Controller(
                window,
                Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([](HRESULT result,
                                                                                       ICoreWebView2Controller
                                                                                           *c) -> HRESULT {
                    if (closing)
                        return S_OK;
                    if (FAILED(result) || !c)
                    {
                        MessageBoxW(window, L"Unable to open the FaceLogin Console interface.",
                                    L"FaceLogin", MB_ICONERROR);
                        DestroyWindow(window);
                        return S_OK;
                    }
                    controller = c;
                    c->get_CoreWebView2(&view);
                    SyncWebView(window);
                    ComPtr<ICoreWebView2Controller2> controller2;
                    if (SUCCEEDED(controller.As(&controller2)))
                        controller2->put_DefaultBackgroundColor(StartupBackground);
                    ComPtr<ICoreWebView2Settings> settings;
                    view->get_Settings(&settings);
                    settings->put_AreDevToolsEnabled(FALSE);
                    settings->put_AreDefaultContextMenusEnabled(FALSE);
                    settings->put_IsZoomControlEnabled(FALSE);
                    controller->put_ZoomFactor(1.0);
                    ComPtr<ICoreWebView2Settings5> settings5;
                    if (SUCCEEDED(settings.As(&settings5))) settings5->put_IsPinchZoomEnabled(FALSE);
                    ComPtr<ICoreWebView2Settings9> settings9;
                    customTitleBarAvailable = SUCCEEDED(settings.As(&settings9)) &&
                                               SUCCEEDED(settings9->put_IsNonClientRegionSupportEnabled(TRUE));
                    ComPtr<ICoreWebView2_3> v3;
                    view.As(&v3);
                    if (!v3)
                    {
                        DestroyWindow(window);
                        return E_FAIL;
                    }
                    auto web = fl::ExeDir() / L"web";
                    v3->SetVirtualHostNameToFolderMapping(L"facelogin.local", web.c_str(),
                                                          COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
                    EventRegistrationToken token{};
                    view->add_NavigationStarting(
                        Callback<ICoreWebView2NavigationStartingEventHandler>(
                            [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
                                LPWSTR uri = nullptr;
                                args->get_Uri(&uri);
                                bool allowed =
                                    uri && std::wstring_view(uri).starts_with(L"https://facelogin.local/");
                                CoTaskMemFree(uri);
                                if (!allowed)
                                    args->put_Cancel(TRUE);
                                return S_OK;
                            })
                            .Get(),
                        &token);
                    view->add_NavigationCompleted(
                        Callback<ICoreWebView2NavigationCompletedEventHandler>(
                            [](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT {
                                BOOL loaded = FALSE;
                                COREWEBVIEW2_WEB_ERROR_STATUS error{};
                                if (!closing && SUCCEEDED(args->get_IsSuccess(&loaded)) && !loaded &&
                                    SUCCEEDED(args->get_WebErrorStatus(&error)) &&
                                    error != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED)
                                {
                                    SetCustomTitleBar(false);
                                    ShowStartupWindow();
                                }
                                return S_OK;
                            })
                            .Get(),
                        &token);
                    view->add_ProcessFailed(
                        Callback<ICoreWebView2ProcessFailedEventHandler>(
                            [](ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *args) -> HRESULT {
                                COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                                if (!closing && SUCCEEDED(args->get_ProcessFailedKind(&kind)) &&
                                    (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                                     kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED))
                                {
                                    SetCustomTitleBar(false);
                                    ShowStartupWindow();
                                }
                                return S_OK;
                            })
                            .Get(),
                        &token);
                    view->add_NewWindowRequested(
                        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                            [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
                                args->put_Handled(TRUE);
                                return S_OK;
                            })
                            .Get(),
                        &token);
                    view->add_WebMessageReceived(
                        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                            [](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
                                LPWSTR source = nullptr;
                                args->get_Source(&source);
                                bool trusted = source && std::wstring_view(source).starts_with(
                                                             L"https://facelogin.local/");
                                CoTaskMemFree(source);
                                if (!trusted)
                                    return E_ACCESSDENIED;
                                LPWSTR json = nullptr;
                                args->get_WebMessageAsJson(&json);
                                try
                                {
                                    auto request = fl::Json::parse(fl::Utf8(json));
                                    HandleMessage(request);
                                }
                                catch (...)
                                {
                                }
                                CoTaskMemFree(json);
                                return S_OK;
                            })
                            .Get(),
                        &token);
                    if (FAILED(view->Navigate(settingsOnly ? L"https://facelogin.local/index.html?mode=admin"
                                                          : setupMode ? L"https://facelogin.local/index.html?mode=setup"
                                                                      : L"https://facelogin.local/index.html")))
                        ShowStartupWindow();
                    return S_OK;
                }).Get());
        }).Get());
    if (FAILED(hr))
    {
        MessageBoxW(window, L"WebView2 Runtime is required.", L"FaceLogin", MB_ICONERROR);
        DestroyWindow(window);
    }
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (work.joinable())
        work.join();
    if (snapshotWork.joinable())
        snapshotWork.join();
    view.Reset();
    controller.Reset();
    UnregisterClassW(wc.lpszClassName, instance);
    CoUninitialize();
    return 0;
}
