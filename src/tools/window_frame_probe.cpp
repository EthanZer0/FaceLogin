// Standalone DWM experiment. Never connects to the Broker or loads product data.
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <wrl.h>
#include <WebView2.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <array>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
namespace {
constexpr DWORD Style = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX;
constexpr COLORREF Background = RGB(244, 247, 246);
constexpr int Header = 200;
constexpr int FirstMode = 100;
constexpr int BorderId = 110;
constexpr int ExtensionId = 111;
constexpr int CornerId = 113;
constexpr int ReferenceId = 114;
constexpr const wchar_t *ReferenceClass = L"FaceLoginUntouchedNativeFrame";
const std::array<const wchar_t *, 4> Names{
    L"1 完整系统框架", L"2 全窗口客户区", L"3 保留系统三侧", L"4 三侧 + WebView2"};

struct Probe {
    HWND window{}, border{}, extension{}, corners{}, info{}, closeButton{}, reportButton{}, referenceButton{}, reference{};
    std::array<HWND, 4> modes{};
    HFONT font{};
    int mode = 0;
    bool selfTest = false, closing = false, webReady = false;
    bool failed = false;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    std::filesystem::path directory, report;
    std::ofstream log;

    int Px(int dip) const { return MulDiv(dip, GetDpiForWindow(window), 96); }
    bool Retained() const { return mode >= 2; }
    RECT Frame(UINT dpi) const {
        RECT r{};
        AdjustWindowRectExForDpi(&r, Style, FALSE, 0, dpi);
        if (mode == 1) return {};
        if (Retained()) r.top = 0;
        return r;
    }
    void Check(bool pass, const char *name) {
        log << (pass ? "PASS " : "FAIL ") << name << '\n';
        failed |= !pass;
        log.flush();
    }
    void Snapshot(const char *reason) {
        RECT outer{}, client{}, visible{};
        POINT origin{};
        GetWindowRect(window, &outer);
        GetClientRect(window, &client);
        ClientToScreen(window, &origin);
        const auto hr = DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible));
        log << reason << " mode=" << mode + 1 << " dpi=" << GetDpiForWindow(window)
            << " style=" << std::hex << GetWindowLongPtrW(window, GWL_STYLE) << std::dec
            << " outer=" << outer.left << ',' << outer.top << ',' << outer.right << ',' << outer.bottom
            << " client=" << client.right << 'x' << client.bottom
            << " clientOrigin=" << origin.x << ',' << origin.y
            << " visibleHr=" << std::hex << hr << std::dec
            << " visible=" << visible.left << ',' << visible.top << ',' << visible.right << ',' << visible.bottom << '\n';
        // EXTENDED_FRAME_BOUNDS describes visible bounds, not the shadow extent.
        const auto text = std::wstring(Names[mode]) + L"    DPI " + std::to_wstring(GetDpiForWindow(window)) +
            L"    客户区 " + std::to_wstring(client.right) + L" × " + std::to_wstring(client.bottom) +
            L" px\r\n" + (mode == 1 ? L"全窗口客户区，四侧扩展 1 px；圆角由下拉框控制。" :
                mode == 0 ? L"完整系统框架；纯默认窗口请点击“原生基准”。" :
                L"保留左、右、底部系统框架，只移除标题栏。") +
            (mode == 3 ? (webReady ? L" WebView2 已加载。" : L" WebView2 加载中。") : L"");
        if (info) SetWindowTextW(info, text.c_str());
        log.flush();
    }
    MARGINS Margins() const {
        if (mode == 0) return {};
        if (mode == 1) return {1, 1, 1, 1};
        switch (SendMessageW(extension, CB_GETCURSEL, 0, 0)) {
        case 1: return {0, 0, 1, 0};
        case 2: return {1, 1, 1, 1};
        case 3: return {-1, -1, -1, -1};
        default: return {};
        }
    }
    void Material() {
        const DWORD policy = DWMNCRP_ENABLED;
        const auto policyHr = DwmSetWindowAttribute(window, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));
        const auto margins = Margins();
        const auto marginHr = DwmExtendFrameIntoClientArea(window, &margins);
        const auto selected = SendMessageW(corners, CB_GETCURSEL, 0, 0);
        const DWORD corner = selected == 1 ? DWMWCP_ROUND : selected == 2 ? DWMWCP_ROUNDSMALL : DWMWCP_DEFAULT;
        const auto cornerHr = DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        const DWORD color = SendMessageW(border, BM_GETCHECK, 0, 0) == BST_CHECKED ?
            DWMWA_COLOR_NONE : DWMWA_COLOR_DEFAULT;
        const auto borderHr = DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &color, sizeof(color));
        log << "material margins=" << margins.cxLeftWidth << ',' << margins.cxRightWidth << ','
            << margins.cyTopHeight << ',' << margins.cyBottomHeight << " hideBorder=" << (color == DWMWA_COLOR_NONE)
            << " corner=" << corner
            << " hr(policy,extend,corner,border)=" << std::hex << policyHr << ',' << marginHr << ','
            << cornerHr << ',' << borderHr << std::dec << '\n';
        log.flush();
    }
    SIZE TargetSize() const {
        const UINT dpi = GetDpiForWindow(window);
        const auto frame = Frame(dpi);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
        const auto &work = monitor.rcWork;
        const LONG gap = Px(12);
        return {std::max<LONG>(1, std::min<LONG>(Px(760) + frame.right - frame.left, work.right - work.left - 2 * gap)),
                std::max<LONG>(1, std::min<LONG>(Px(600) + frame.bottom - frame.top, work.bottom - work.top - 2 * gap))};
    }
    void Fit() {
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
        const auto &work = monitor.rcWork;
        RECT current{};
        GetWindowRect(window, &current);
        const LONG gap = Px(12);
        const auto [width, height] = TargetSize();
        const LONG x = std::clamp(current.left, work.left + gap, work.right - gap - width);
        const LONG y = std::clamp(current.top, work.top + gap, work.bottom - gap - height);
        SetWindowPos(window, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    void Layout() {
        if (!info) return;
        RECT r{};
        GetClientRect(window, &r);
        const int buttonWidth = std::max<LONG>(1, (r.right - Px(32) - Px(18)) / 4);
        for (int i = 0; i < 4; ++i)
            MoveWindow(modes[i], Px(16) + i * (buttonWidth + Px(6)), Px(36), buttonWidth, Px(34), TRUE);
        MoveWindow(border, Px(16), Px(80), Px(170), Px(28), TRUE);
        MoveWindow(extension, Px(200), Px(80), Px(245), Px(180), TRUE);
        MoveWindow(corners, Px(200), Px(116), Px(245), Px(180), TRUE);
        MoveWindow(info, Px(16), Px(152), r.right - Px(32), Px(44), TRUE);
        MoveWindow(closeButton, r.right - Px(76), Px(4), Px(60), Px(26), TRUE);
        MoveWindow(reportButton, Px(460), Px(80), Px(90), Px(28), TRUE);
        MoveWindow(referenceButton, Px(560), Px(80), Px(110), Px(28), TRUE);
        if (controller) {
            r.top = std::min<LONG>(Px(Header), r.bottom);
            controller->put_Bounds(r);
            controller->put_IsVisible(mode == 3 && !IsIconic(window) && !selfTest);
        }
    }
    void Fonts() {
        const auto previous = font;
        font = CreateFontW(-Px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        for (auto h : modes) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        for (auto h : {border, extension, corners, info, closeButton, reportButton, referenceButton}) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (previous) DeleteObject(previous);
    }
    void Select(int selected) {
        mode = selected;
        // Mode 2 retains the shipped host's frame configuration; corner
        // preference is independent so its effect can be compared in place.
        SendMessageW(border, BM_SETCHECK, mode == 1 ? BST_CHECKED : BST_UNCHECKED, 0);
        EnableWindow(border, mode != 1);
        EnableWindow(extension, Retained());
        for (int i = 0; i < 4; ++i)
            SendMessageW(modes[i], BM_SETSTYLE, i == mode ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON, TRUE);
        Fit();
        Material();
        Layout();
        InvalidateRect(window, nullptr, TRUE);
        Snapshot("select");
    }
    HWND CreateReference(bool visible) {
        // A separate top-level HWND: no custom NCCALCSIZE, frame extension,
        // corner preference, hit testing, fixed sizing, or activation handlers.
        // Its WNDPROC is literally DefWindowProcW, including default painting.
        const auto h = CreateWindowExW(0, ReferenceClass,
            L"原生基准：无 DWM 定制，可缩放；请先激活窗口再观察阴影",
            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, Px(700), Px(500),
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        log << "untouchedNativeReference created=" << (h != nullptr) << " noDwmCalls=1\n";
        log.flush();
        if (visible && h) ShowWindow(h, SW_SHOWNORMAL);
        return h;
    }
    void StartWeb() {
        const auto cache = directory / L"WebView2";
        const auto hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, cache.c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [this](HRESULT result, ICoreWebView2Environment *env) -> HRESULT {
                    if (closing) return S_OK;
                    if (FAILED(result) || !env) { WebError(result); return S_OK; }
                    const auto create = env->CreateCoreWebView2Controller(window,
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [this](HRESULT result, ICoreWebView2Controller *value) -> HRESULT {
                                if (closing) return S_OK;
                                if (FAILED(result) || !value) { WebError(result); return S_OK; }
                                controller = value;
                                const auto get = value->get_CoreWebView2(&web);
                                if (FAILED(get) || !web) { WebError(get); return S_OK; }
                                ComPtr<ICoreWebView2Controller2> c2;
                                if (SUCCEEDED(controller.As(&c2))) c2->put_DefaultBackgroundColor({255, 244, 247, 246});
                                ComPtr<ICoreWebView2Settings> settings;
                                web->get_Settings(&settings);
                                settings->put_IsZoomControlEnabled(FALSE);
                                settings->put_AreDefaultContextMenusEnabled(FALSE);
                                controller->put_ZoomFactor(1.0);
                                EventRegistrationToken token{};
                                web->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                    [this](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT {
                                        BOOL success = FALSE;
                                        args->get_IsSuccess(&success);
                                        webReady = success != FALSE;
                                        log << "webNavigation success=" << success << '\n';
                                        Snapshot("webReady");
                                        if (selfTest) {
                                            Check(webReady, "WebView2 navigation");
                                            RECT expected{}, actual{};
                                            GetClientRect(window, &expected);
                                            expected.top = std::min<LONG>(Px(Header), expected.bottom);
                                            controller->get_Bounds(&actual);
                                            Check(EqualRect(&expected, &actual), "WebView2 fits actual client area");
                                            PostMessageW(window, WM_CLOSE, 0, 0);
                                        }
                                        return S_OK;
                                    }).Get(), &token);
                                Layout();
                                const auto navigate = web->NavigateToString(LR"html(<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<style>*{box-sizing:border-box}html,body{margin:0;height:100%;background:#f4f7f6;color:#243831;font:14px 'Segoe UI','Microsoft YaHei',sans-serif;user-select:none}.sample{height:100%;display:grid;place-content:center;text-align:center;padding:24px}h1{font-size:24px;font-weight:600}p{line-height:1.8;color:#52675f}</style>
<div class="sample"><h1>WebView2 框架对照</h1><p>此区域只显示内嵌测试页面，不加载 Console 数据。<br>请比较窗口顶部、左右及底部的系统阴影。<br>先观察默认边框，再单独切换隐藏边框或框架扩展。</p></div></html>)html");
                                if (FAILED(navigate)) WebError(navigate);
                                return S_OK;
                            }).Get());
                    if (FAILED(create)) WebError(create);
                    return S_OK;
                }).Get());
        if (FAILED(hr)) WebError(hr);
    }
    void WebError(HRESULT hr) {
        log << "WebView2 error=" << std::hex << hr << std::dec << '\n';
        log.flush();
        if (selfTest) {
            Check(false, "WebView2 initialization");
            PostMessageW(window, WM_CLOSE, 0, 0);
        } else if (info) SetWindowTextW(info, L"WebView2 加载失败。前三种原生窗口模式仍可使用，错误码已写入日志。");
    }
    void TestNative() {
        for (int i = 0; i < 4; ++i) {
            Select(i);
            RECT outer{}, client{};
            POINT origin{};
            GetWindowRect(window, &outer);
            GetClientRect(window, &client);
            ClientToScreen(window, &origin);
            const auto frame = Frame(GetDpiForWindow(window));
            const auto target = TargetSize();
            Check(outer.right - outer.left == target.cx && outer.bottom - outer.top == target.cy,
                "fixed bounds allow mode-specific client-size compensation");
            Check(client.right == outer.right - outer.left - (frame.right - frame.left) &&
                client.bottom == outer.bottom - outer.top - (frame.bottom - frame.top), "frame/client dimensions agree");
            Check(i == 0 ? origin.y > outer.top : origin.y == outer.top, "native versus custom caption geometry");
            Check(i == 1 ? origin.x == outer.left : origin.x > outer.left, "retained side inset");
            const auto hit = SendMessageW(window, WM_NCHITTEST, 0, MAKELPARAM(outer.left + 1, outer.top + 1));
            Check(hit != HTLEFT && hit != HTRIGHT && hit != HTTOP && hit != HTBOTTOM &&
                hit != HTTOPLEFT && hit != HTTOPRIGHT && hit != HTBOTTOMLEFT && hit != HTBOTTOMRIGHT, "edge cannot resize");
            SendMessageW(window, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
            RECT after{};
            GetWindowRect(window, &after);
            Check(!IsZoomed(window) && EqualRect(&outer, &after), "maximize command is blocked");
            HRGN region = CreateRectRgn(0, 0, 0, 0);
            Check(GetWindowRgn(window, region) == ERROR, "no custom window region");
            DeleteObject(region);
        }
        // Compare both border states and every extension without changing geometry.
        RECT baseline{};
        GetClientRect(window, &baseline);
        for (int hide = 0; hide < 2; ++hide) {
            SendMessageW(border, BM_SETCHECK, hide ? BST_CHECKED : BST_UNCHECKED, 0);
            for (int ext = 0; ext < 4; ++ext) {
                SendMessageW(extension, CB_SETCURSEL, ext, 0);
                Material();
                RECT actual{};
                GetClientRect(window, &actual);
                Check(EqualRect(&baseline, &actual), "material does not resize client area");
            }
        }
        for (int corner = 0; corner < 3; ++corner) {
            SendMessageW(corners, CB_SETCURSEL, corner, 0);
            Material();
            RECT actual{};
            GetClientRect(window, &actual);
            Check(EqualRect(&baseline, &actual), "corner preference does not resize client area");
        }
        const auto native = CreateReference(false);
        Check(native != nullptr, "untouched native reference created");
        if (native) {
            const auto proc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(native, GWLP_WNDPROC));
            Check(proc == DefWindowProcW, "reference uses the system window procedure directly");
            Check((GetWindowLongPtrW(native, GWL_STYLE) & WS_OVERLAPPEDWINDOW) == WS_OVERLAPPEDWINDOW,
                "reference keeps standard resize and maximize styles");
            DestroyWindow(native);
        }
    }
    LRESULT Proc(UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_NCCALCSIZE && mode != 0) {
            if (!Retained()) return 0;
            auto rect = w ? &reinterpret_cast<NCCALCSIZE_PARAMS *>(l)->rgrc[0] : reinterpret_cast<RECT *>(l);
            const auto top = rect->top;
            DefWindowProcW(window, msg, w, l);
            rect->top = top;
            return 0;
        }
        if (msg == WM_NCHITTEST) {
            auto hit = DefWindowProcW(window, msg, w, l);
            if (hit >= HTSIZEFIRST && hit <= HTSIZELAST) hit = HTCLIENT;
            if (hit == HTGROWBOX) hit = HTCLIENT;
            if (mode != 0) {
                POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ScreenToClient(window, &p);
                if (p.y >= 0 && p.y < Px(30)) hit = HTCAPTION;
            }
            return hit;
        }
        if (msg == WM_SYSCOMMAND && ((w & 0xfff0) == SC_SIZE || (w & 0xfff0) == SC_MAXIMIZE)) return 0;
        if (msg == WM_NCLBUTTONDBLCLK && w == HTCAPTION) return 0;
        if (msg == WM_GETMINMAXINFO && info) {
            auto limits = reinterpret_cast<MINMAXINFO *>(l);
            const auto size = TargetSize();
            limits->ptMinTrackSize = limits->ptMaxTrackSize = {size.cx, size.cy};
            return 0;
        }
        if (msg == WM_COMMAND) {
            const auto id = LOWORD(w);
            if (id >= FirstMode && id < FirstMode + 4) Select(id - FirstMode);
            else if (id == BorderId || ((id == ExtensionId || id == CornerId) && HIWORD(w) == CBN_SELCHANGE)) {
                Material();
                Snapshot("materialControl");
            }
            else if (id == IDCANCEL) PostMessageW(window, WM_CLOSE, 0, 0);
            else if (id == 112) {
                log.flush();
                ShellExecuteW(window, L"open", report.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            else if (id == ReferenceId) {
                if (IsWindow(reference)) { ShowWindow(reference, SW_RESTORE); SetForegroundWindow(reference); }
                else reference = CreateReference(true);
            }
            return 0;
        }
        if (msg == WM_SIZE) { Layout(); return 0; }
        if (msg == WM_MOVE && controller) controller->NotifyParentWindowPositionChanged();
        if (msg == WM_DPICHANGED) {
            const auto rect = reinterpret_cast<RECT *>(l);
            SetWindowPos(window, nullptr, rect->left, rect->top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            Fonts(); Fit(); Material(); Layout(); Snapshot("dpi");
            return 0;
        }
        if ((msg == WM_ACTIVATE || msg == WM_THEMECHANGED || msg == WM_DWMCOMPOSITIONCHANGED) && info) {
            const auto result = DefWindowProcW(window, msg, w, l);
            Material();
            Snapshot("systemState");
            return result;
        }
        if (msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN) {
            SetBkColor(reinterpret_cast<HDC>(w), Background);
            SetTextColor(reinterpret_cast<HDC>(w), RGB(36, 56, 49));
            return static_cast<LRESULT>(GetClassLongPtrW(window, GCLP_HBRBACKGROUND));
        }
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            const auto dc = BeginPaint(window, &ps);
            RECT r{}; GetClientRect(window, &r);
            FillRect(dc, &r, reinterpret_cast<HBRUSH>(GetClassLongPtrW(window, GCLP_HBRBACKGROUND)));
            const auto old = SelectObject(dc, font);
            SetTextColor(dc, RGB(36, 56, 49)); SetBkMode(dc, TRANSPARENT);
            r.left = Px(16); r.right -= Px(88); r.top = Px(7); r.bottom = Px(30);
            DrawTextW(dc, L"FaceLogin 阴影对照 v2    拖动此处移动窗口", -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            if (mode != 3) {
                GetClientRect(window, &r); r.top = Px(Header);
                DrawTextW(dc, L"请比较窗口外部四侧的阴影与圆角\n\n先保持默认边框，再切换隐藏边框进行对照\n本工具不连接服务、不打开摄像头、不修改账户数据", -1, &r, DT_CENTER | DT_WORDBREAK);
            }
            SelectObject(dc, old); EndPaint(window, &ps); return 0;
        }
        if (msg == WM_TIMER && selfTest) {
            Check(false, "WebView2 initialization completed within 20 seconds");
            PostMessageW(window, WM_CLOSE, 0, 0); return 0;
        }
        if (msg == WM_CLOSE) {
            closing = true;
            if (IsWindow(reference)) DestroyWindow(reference);
            if (controller) controller->Close();
            controller.Reset(); web.Reset();
            DestroyWindow(window); return 0;
        }
        if (msg == WM_DESTROY) { PostQuitMessage(failed ? 1 : 0); return 0; }
        return DefWindowProcW(window, msg, w, l);
    }
};
LRESULT CALLBACK WindowProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto p = reinterpret_cast<Probe *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        p = static_cast<Probe *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
        p->window = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
    }
    return p ? p->Proc(msg, w, l) : DefWindowProcW(h, msg, w, l);
}
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int show) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    Probe p;
    p.selfTest = std::wstring_view(commandLine) == L"--self-test";
    p.directory = std::filesystem::temp_directory_path() / L"FaceLoginWindowFrameProbe" /
        std::to_wstring(GetCurrentProcessId());
    std::filesystem::create_directories(p.directory);
    p.report = p.directory / L"frame-probe.log";
    p.log.open(p.report);
    p.log << "Window frame experiment; no visual result is asserted by self-test.\n";
    WNDCLASSW wc{};
    wc.lpfnWndProc = WindowProc; wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(Background);
    wc.lpszClassName = L"FaceLoginWindowFrameProbe";
    if (!RegisterClassW(&wc)) { DeleteObject(wc.hbrBackground); CoUninitialize(); return 2; }
    WNDCLASSW native{};
    native.lpfnWndProc = DefWindowProcW;
    native.hInstance = instance;
    native.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    native.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    native.lpszClassName = ReferenceClass;
    if (!RegisterClassW(&native)) {
        UnregisterClassW(wc.lpszClassName, instance); DeleteObject(wc.hbrBackground); CoUninitialize(); return 2;
    }
    p.window = CreateWindowExW(0, wc.lpszClassName, L"FaceLogin 窗口阴影对照 v2", Style | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 800, 680, nullptr, nullptr, instance, &p);
    if (!p.window) { UnregisterClassW(ReferenceClass, instance); UnregisterClassW(wc.lpszClassName, instance); DeleteObject(wc.hbrBackground); CoUninitialize(); return 2; }
    for (int i = 0; i < 4; ++i)
        p.modes[i] = CreateWindowW(L"BUTTON", Names[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 1, 1, p.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(FirstMode + i)), instance, nullptr);
    p.border = CreateWindowW(L"BUTTON", L"隐藏系统边框", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 1, 1, p.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(BorderId)), instance, nullptr);
    p.extension = CreateWindowW(L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 1, 1, p.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ExtensionId)), instance, nullptr);
    for (auto text : {L"框架扩展：不扩展", L"框架扩展：仅顶部 1 px", L"框架扩展：四侧 1 px", L"框架扩展：整窗"})
        SendMessageW(p.extension, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(p.extension, CB_SETCURSEL, 0, 0);
    p.corners = CreateWindowW(L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 1, 1, p.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CornerId)), instance, nullptr);
    for (auto text : {L"圆角偏好：系统默认", L"圆角偏好：普通圆角", L"圆角偏好：小圆角（旧配置）"})
        SendMessageW(p.corners, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(p.corners, CB_SETCURSEL, 0, 0);
    p.info = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 1, 1, p.window, nullptr, instance, nullptr);
    p.closeButton = CreateWindowW(L"BUTTON", L"关闭", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 1, 1, p.window, reinterpret_cast<HMENU>(IDCANCEL), instance, nullptr);
    p.reportButton = CreateWindowW(L"BUTTON", L"打开日志", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 1, 1, p.window, reinterpret_cast<HMENU>(112), instance, nullptr);
    p.referenceButton = CreateWindowW(L"BUTTON", L"原生基准", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 1, 1, p.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ReferenceId)), instance, nullptr);
    p.Fonts(); p.Select(0);
    if (p.selfTest) {
        p.TestNative();
        SetTimer(p.window, 1, 20000, nullptr);
    } else ShowWindow(p.window, show);
    p.StartWeb();
    MSG msg{};
    int result = 0;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (!IsDialogMessageW(p.window, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    p.log << "exit=" << (p.failed ? 1 : 0) << '\n'; p.log.flush();
    if (p.font) DeleteObject(p.font);
    UnregisterClassW(ReferenceClass, instance);
    UnregisterClassW(wc.lpszClassName, instance); DeleteObject(wc.hbrBackground);
    CoUninitialize();
    return result == -1 ? 2 : static_cast<int>(msg.wParam);
}
