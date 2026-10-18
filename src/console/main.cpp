#include "fl/protocol.hpp"
#include "fl/storage.hpp"
#include <wrl.h>
#include <WebView2.h>
#include <wincred.h>
#include <shellapi.h>
#include <thread>
#include <mutex>
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
namespace
{
HWND window = nullptr;
ComPtr<ICoreWebView2Controller> controller;
ComPtr<ICoreWebView2> view;
std::atomic_bool busy = false;
std::thread work;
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
    DWORD error = CredUIPromptForWindowsCredentialsW(&info, 0, &package, nullptr, 0, &buffer, &length, &save,
                                                     CREDUIWIN_GENERIC);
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
    delete result;
    busy = false;
}
void HandleMessage(const fl::Json &request)
{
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
    auto action = request.value("action", "");
    try
    {
        if (action == "commit" || action == "password")
        {
            auto secret = CredentialDialog();
            body["credential"] = secret.at("credential");
        }
        if (action == "admin")
        {
            SHELLEXECUTEINFOW info{sizeof(info)};
            info.lpVerb = L"runas";
            auto exe = fl::ExeDir() / L"FaceLoginConsole.exe";
            info.lpFile = exe.c_str();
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
        try
        {
            fl::Message type = action == "health"        ? fl::Message::Health
                               : action == "faces"       ? fl::Message::ListFaces
                               : action == "capture"     ? fl::Message::BeginEnrollment
                               : action == "commit"      ? fl::Message::CommitEnrollment
                               : action == "delete"      ? fl::Message::DeleteFace
                               : action == "settings"    ? fl::Message::Settings
                               : action == "activate"    ? fl::Message::ActivateModel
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
    if (msg == WM_SIZE && controller)
    {
        RECT bounds;
        GetClientRect(h, &bounds);
        controller->put_Bounds(bounds);
    }
    if (msg == WM_APP + 1)
    {
        Respond(reinterpret_cast<fl::Json *>(l));
        return 0;
    }
    if (msg == WM_CLOSE && busy)
    {
        MessageBoxW(h, fl::Wide(fl::Locale("console.wait")).c_str(), L"FaceLogin", MB_OK);
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}
} // namespace
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"FaceLogin3.Console";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    window = CreateWindowExW(0, wc.lpszClassName, L"FaceLogin 3", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                             CW_USEDEFAULT, 1100, 760, nullptr, nullptr, instance, nullptr);
    ShowWindow(window, show);
    auto data = std::filesystem::temp_directory_path() / L"FaceLogin3.WebView";
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, data.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([](HRESULT result,
                                                                                ICoreWebView2Environment *env)
                                                                                 -> HRESULT {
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
                    if (FAILED(result) || !c)
                    {
                        DestroyWindow(window);
                        return S_OK;
                    }
                    controller = c;
                    c->get_CoreWebView2(&view);
                    RECT bounds;
                    GetClientRect(window, &bounds);
                    controller->put_Bounds(bounds);
                    ComPtr<ICoreWebView2Settings> settings;
                    view->get_Settings(&settings);
                    settings->put_AreDevToolsEnabled(FALSE);
                    settings->put_AreDefaultContextMenusEnabled(FALSE);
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
                    view->Navigate(L"https://facelogin.local/index.html");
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
    view.Reset();
    controller.Reset();
    CoUninitialize();
    return 0;
}
