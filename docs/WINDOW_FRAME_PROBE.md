# Windows 原生框架与阴影对照工具

这是开发验证工具，不属于 Console 的产品功能，也不随正式安装程序部署。
工具不连接 Broker，不加载模型，不打开摄像头，不读写账户库、认证配置或安装注册表。

## 使用

运行 `FaceLoginWindowFrameProbe.exe`，保持相邻运行库文件。第 4 种模式需要已安装 WebView2 Runtime。
四种模式共用一个窗口，通过顶部按钮切换；自定义顶栏模式可拖动顶部文字区域，点击“关闭”或按 Alt+F4 退出。
Tab 可切换控件焦点，空格或回车可操作按钮，下拉框可使用方向键。

| 模式 | 框架处理 | 内容 |
| --- | --- | --- |
| 1 标准系统窗口 | 标准系统标题栏与完整框架 | 原生 GDI 测试内容 |
| 2 当前 Console | 全窗口客户区，隐藏边框，四侧扩展 1 物理像素 | 原生 GDI 测试内容，用于隔离宿主框架配置 |
| 3 保留系统三侧 | 默认客户区计算后恢复顶部坐标，保留左、右、底部系统框架 | 原生 GDI 测试内容 |
| 4 三侧 + WebView2 | 与模式 3 相同 | 不透明、无网络资源的内嵌测试网页 |

所有模式请求同样的小圆角偏好，并使用固定客户区 760 × 600 DIP；工作区不足时收紧尺寸。
它们保留 WS_CAPTION 与 WS_THICKFRAME，但拦截边缘缩放命中、缩放及最大化命令，并设置相等的最小/最大跟踪尺寸。
模式 1 是系统框架基准，仍保留实验统一的固定大小与圆角偏好，不代表完全未经配置的普通应用。

## 建议对照顺序（由用户视觉验收）

1. 在同一位置、同一背景上比较模式 1 与模式 2 的顶部、两侧和底部阴影。
2. 切换到模式 3，保持“不扩展”和未选中的“隐藏系统边框”，与模式 1 比较。
3. 只切换“隐藏系统边框”，观察阴影及可见边框是否改变。
4. 在相同边框选项下，分别观察不扩展、仅顶部 1 px、四侧 1 px、整窗扩展。
5. 进入模式 4，用相同的边框和扩展配置，与模式 3 比较。切换模式会重置边框勾选状态，扩展选择会保留。
6. 检查圆角、白边/黑边、边缘光标、拖动、激活切换、最小化恢复和不同 DPI 显示器。

请按“模式、是否隐藏边框、框架扩展选项、四侧阴影、圆角/边框异常”反馈。
若标准系统框架模式与三侧框架模式相同，而与当前 Console 模式不同，才有依据优先将三侧框架路径合入产品。
若四种模式都只有底部明显，则应继续调查同机对照与系统环境，不直接将其认定为已查明的系统限制。

## 日志与自动验证

点击“打开日志”可查看当前进程的日志，路径为 `%TEMP%\FaceLoginWindowFrameProbe\<PID>\frame-probe.log`。
WebView2 的独立临时用户数据位于同一进程目录的 `WebView2` 子目录；不复用 Console 的浏览器数据。
日志记录 DPI、窗口样式、外部尺寸、客户区尺寸、客户区屏幕原点、DWM 可见边界和各 API 的 HRESULT。
`DWMWA_EXTENDED_FRAME_BOUNDS` 表示可见窗口边界，不能作为阴影外扩范围的测量结果。

`FaceLoginWindowFrameProbe.exe --self-test` 创建隐藏窗口，验证四模式的客户区/框架尺寸、目标大小补偿、
标题栏几何、边缘不进入缩放、最大化被拦截、未设置自定义区域、边框/扩展选项不改变客户区，
以及 WebView2 导航与实际客户区边界。退出码 0 为成功，非零为失败。
自检不验证阴影、圆角的视觉效果，不把 HRESULT 成功解释为阴影观感通过。

## 构建

已具备主项目依赖和 MSVC 工具链的环境下运行 `scripts/build-window-frame-probe.ps1`。
脚本显式构建 EXCLUDE_FROM_ALL 目标、运行隐藏自检，并输出 `dist/window-frame-probe` 与便携 ZIP。
自检日志另存为 `out/window-frame-probe-self-test.log`。
无需重新打包模型或重装产品。

## 实现参考

- Electron `ElectronDesktopWindowTreeHostWin::GetClientAreaInsets`：保留三侧框架区域，并区分客户区与完整窗口尺寸。
  https://github.com/electron/electron/blob/main/shell/browser/ui/win/electron_desktop_window_tree_host_win.cc
- FramelessHelper 的 WM_NCCALCSIZE 保留框架路径：默认计算后恢复原始顶部位置。
  https://github.com/wangwenx190/framelesshelper/blob/main/src/core/framelesshelper_win.cpp
- 微软 GetWindowRect：不可见缩放边缘与 DWM 可见窗口边界的区别。
  https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getwindowrect
