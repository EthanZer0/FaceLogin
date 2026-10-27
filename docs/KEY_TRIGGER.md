# 锁屏按键触发与仅状态条模式

实现日期：2026-10-27。基于新项目提交 300bcdb；原项目保持 826abbd。本轮修改 Credential Provider 及共享语言资源，不修改模型、IPC 协议、Broker、数据库或 Windows 凭据打包规则。

## 交互行为

- FaceLogin 磁贴处于选中状态，LogonUI 父窗口、键盘监听和 UI 回调可用时，只显示中央深色状态条。四个原生字段（标题、提示、提交、切换密码）全部隐藏。Windows 自身的密码、PIN 和登录选项仍由系统提供。
- 无法建立图形窗口、监听线程、输入桌面检查或字段回调时隐藏状态条，恢复原生文字、开始识别按钮和密码切换链接。先成功隐藏全部字段，再显示状态条；字段更新失败不继续叠加图形提示。
- 初次激活、重新进入输入上下文时建立按键基线，并等待 350ms；新按下的有效按键再延迟 80ms 检查上下文。每 40ms 读取 GetAsyncKeyState 高位，不依赖低位，不存储或记录字符、密码或按键历史。
- 鼠标、Tab、Esc、独立修饰键、Win、Apps 和 Ctrl/Alt/Win 组合键不触发识别。Esc 取消尚未提交的识别或待提交结果。按住不放、同时按多个键或识别期间敲键均不会产生第二个认证任务。
- 识别失败或取消后等待新的按下边沿，不自动循环尝试。输入桌面或前台根窗口不符合当前 LogonUI 上下文时不采样、不触发；活动期间离开该上下文会取消未提交任务。
- 原有冷启动自动识别仍通过 Broker 的 ClaimAutomaticAttempt 授权。按键、原生按钮、自动识别共用 AttemptRunner，同一时间仅有一次 Broker 请求。

## 生命周期与凭据交接

AttemptRunner 持有单次操作的取消标志、身份、管道和敏感缓冲区。进度和终态带独立 attempt ID，取消后的迟到进度和成功结果均被丢弃。Ready 最长保留 5 秒；消费和超时清除受同一互斥锁保护，重复消费不能再获得凭据。过期计时不在 COM 显示线程中执行。

Connect 是现有 Windows 提交流程的适配器：加入已有任务或启动一次任务，等待时调度 COM 调用；Ready 时直接返回。GetSerialization 消费一次结果并调用现有 fl::Serialize，密码随即擦除；交接前再次校验当前选中状态和激活代数。ReportResult 仍向 Broker 回报 Windows 的最终结果。

后台认证只发送非阻塞 UI 唤醒。独立 COM 通知线程通过 GIT 获取凭据字段事件和 Provider 事件代理。普通进度仅更新字段/状态条；Ready 才通知 CredentialsChanged，成功通知的 attempt ID 在 UI 重新绑定后保留，避免重复通知。COM 回调在内部锁之外执行。

同一场景、同一 Windows 会话的 SetUsageScenario 保留原 Credential；UnAdvise 停止监听并撤销当前 UI 绑定，保留进行中的任务和未过期结果。真正取消选中、改变场景/会话或销毁 Provider 时取消任务。每次监听激活有独立 generation，旧回调无法启动或取消新任务；显示快照有递增序号，迟到快照不覆盖新状态。

后台线程持有 Credential 引用及 DLL 模块引用，完成并销毁捕获对象后通过 FreeLibraryAndExitThread 释放模块。UI 线程只发停止信号，不 join 认证线程；不会强制终止 LogonUI。

## 自动验证与边界

- 原生测试从 43 项增加到 56 项，覆盖按键基线/去抖/重复、组合键、Esc、上下文丢失、一次认证/一次消费、取消后的迟到结果、结果过期、销毁取消、字段回退、同场景 COM 对象保留及取消选中后拒绝迟到 Connect。
- 认证任务测试注入本地假后端，不连接 Broker、摄像头或真实账户；COM 测试使用无法提供父窗口的假事件对象，不创建锁屏窗口，不注册 Provider。
- 前端 22 项测试、TypeScript 与生产构建通过。中英韩增加等待、取消、过期及启动失败提示。
- 真实安全桌面的按键可见性、仅状态条最终布局、自动提交与 Windows 认证、UI 重新枚举、不同 DPI/屏幕阅读器仍待用户验收。单元测试不能替代真实本地/MSA/AD 登录，也不作为 issue #26 全账户验收通过的证明。

## 本机交付

构建输出在 out/build/bin/Release；未签名开发安装包在 dist/FaceLogin3Setup-dev-unsigned.exe。安装目录更新前将旧 DLL 备份到 ProgramData/FaceLogin3/backups 下独立目录，并比较安装文件和构建文件的 SHA-256。

本轮开始时 3.0 Credential Provider 未注册，FaceLoginBroker3 已停止；本轮保持其状态，不执行 install/enable/recover，不改动真实人脸档案和认证配置。开发安装包自身仍遵循既有流程：安装服务，但不自动启用 Provider。需启用并启动现有组件后才能实测按键登录，直接打开 Console EXE 不会启用登录组件。

用户验收建议：

1. 选择 FaceLogin 后只出现状态条；初始按住按键不触发，新按键开始识别。
2. 识别中连按不重复启动；Esc 取消后须新按键重试。
3. Tab、Win、Ctrl/Alt 组合键和密码/PIN 对话框不触发；切换其他登录方式后提示条消失。
4. 人脸验证通过仅提交一次；Windows 拒绝时保留错误，等待新触发。
5. 检查原有冷启动自动识别、锁屏/注销后登录、不同 DPI 及显示器；将实测结果与自动测试分开记录。

## 准备实测

目前服务和 Provider 均停用。如需在本机验收，先在管理员 PowerShell 执行下列现有部署命令，再自行进入锁屏测试；本轮没有代为执行这些命令。enable 会检查服务/模型，并按既有流程备份、停用旧版登录组件。

```powershell
Start-Service FaceLoginBroker3
& 'C:\Program Files\FaceLogin3\FaceLoginDeploy.exe' enable
```

恢复入口仍为 Console 诊断页面的“恢复系统登录”按钮。
