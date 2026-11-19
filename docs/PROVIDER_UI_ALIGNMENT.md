# 锁屏凭据界面：原版调查与 3.0 对齐

> 本文记录首次界面对齐的实现。后续“仅状态条＋按键触发”的当前行为与验收见 [KEY_TRIGGER.md](KEY_TRIGGER.md)。

日期：2026-10-27。原版基线 `826abbd`，新项目改动基于 `4c1c1c4`。本轮未修改原项目，也未自动锁屏或执行真实 Windows 登录。

## 原版设计与对齐结果

调查入口为原项目的 `credential_provider/FaceLoginProvider.cpp`、`FaceLoginCredential.cpp` 和 `status_overlay.h/.cpp`。

原版并非普通的标题/状态文字磁贴。它把标题和主要状态收敛到屏幕中央的深色状态条：背景 RGB(31,36,44)、整体透明度 226/255、10 DIP 圆角、约 52 DIP 高，宽度随文字在 260–720 DIP 内变化并受显示器边界约束。14pt 中等字重文字配合左侧色条，灰色表示等待，绿色表示进行中或人脸验证通过，黄色表示姿态/活体指导，红色表示失败。原版不显示摄像头画面或人脸照片。

3.0 本轮接入相同的中心状态条设计及状态色，字体采用 Segoe UI，兼容 Windows 10 的字体环境。只有当前 FaceLogin 磁贴被选中且 UI 已绑定时显示；取消、切换磁贴、解除绑定及提交 Windows 凭据后隐藏。图形窗创建或渲染失败时保留 Windows 原生文字回退。

初始化阶段把 `model.loading` 和 `camera.warming` 统一映射为 `provider.preparing`，只显示一句短提示“正在准备…”，避免模型加载和摄像头预热阶段反复切换文案；Console 仍保留细分状态用于诊断。

| 项目 | 3.0 实现 |
|---|---|
| 等待 | 提示点击“开始识别”，不声称支持任意按键 |
| 准备/识别 | 显示服务提供的本地化进度；重复状态不重复重绘或推送原生字段 |
| 质量指导 | 多脸、距离、模糊、未匹配和活体等待使用黄色提示 |
| 人脸验证通过 | 显示“人脸验证通过，正在提交凭据”，不提前声称 Windows 登录成功 |
| 提交凭据后 | 隐藏中心状态条，等待 Windows 处理结果 |
| Windows 拒绝 | 保留错误原因并允许手动重试，不自动循环提交 |
| 密码/PIN 入口 | 保留现有切换入口，状态条不获取焦点或接收输入 |
| 原生提交按钮 | 保留有效的可见字段锚点；图形状态条可用时锚点仅显示简短动作/标题，回退时显示完整状态 |

原版依靠输入检测线程触发识别，因此隐藏了原生提交按钮。3.0 同样只实现 `ICredentialProviderCredential`，不再实现 `IConnectableCredentialProviderCredential`：识别在 `Advise`/`SetSelected` 后异步进行，Ready 后通过 `CredentialsChanged` 重枚举并由 `GetSerialization` 交付，避免 LogonUI 在 `Connect` 中同步等待造成加载页阻塞。本轮保留“开始识别”操作，未搬入全局键盘轮询、旧版认证线程、账户分类或旧凭据打包代码。

## 实现边界与生命周期

图形提示是 LogonUI 所属的非交互系统 STATIC 窗口，不使用 DLL 自定义窗口过程、外部窗口或 WebView。窗口隐藏/销毁后不留下指向已卸载 DLL 的窗口回调。状态条只接收显示文本、色调及可见性；不接收账户密码、图像或模型向量。

父窗口通过 Windows 的 [OnCreatingWindow 接口](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovidercredentialevents-oncreatingwindow) 获取。UI 事件通过 [COM 全局接口表跨公寓获取有效代理](https://learn.microsoft.com/en-us/windows/win32/com/accessing-interfaces-across-apartments)，解除绑定时撤销注册。事件调用不在内部互斥锁中进行；状态更新使用原生字段更新，不调用 CredentialsChanged 重新枚举凭据。原有切换密码流程仍可触发必要的凭据重枚举。

原生 QueryContinue/状态通道继续使用，身份解析、Negotiate 包查询与登录/解锁序列化保持在原有模块。没有加载模型进入 Provider，没有改动 Broker、Vision、Capture 或数据库。

## 自动验证

- 原生 43 项测试通过，含原有身份/序列化及 issue #26 相关回归。
- 新增 8 项测试：状态配色、可见性、DPI/负坐标显示器、长文案和小屏边界；COM 无需注册加载、父窗口获取失败回退、解绑后回调撤销、Windows 拒绝后保持错误及不自动重试、重复选中不推送相同字段。
- COM 测试的父窗口回调故意失败，不创建实际锁屏窗口、不连接摄像头、不提交账户凭据，也不写入 Provider 注册。
- 前端 22 项测试及 TypeScript/Vite 构建通过，语言包保持中英韩键一致。
- 尚未验证真实安全桌面的绘制、原生按钮最终布局、屏幕阅读器、跨显示器切换、各 DPI 实际显示、锁屏/注销后登录或 MSA/AD 认证。

## 安装和验收

已生成新版 DLL、语言资源和未签名开发安装包。替换前在 ProgramData 的受保护 backups 目录备份原 Provider DLL；没有备份或读取用户凭据数据库。

当前系统 **未注册 3.0 Provider**。本轮保持注册状态不变，不执行 enable/recover，不重启或终止 LogonUI。因此仅更新文件不会让锁屏自动出现新版界面。后续启用新版组件后，需由用户完成真实锁屏视觉与登录验收；本轮自动测试不能作为已修复全部账户登录问题的证明。

用户验收重点：中心状态条位置/大小/圆角/文字，灰绿黄红状态切换；手动开始与密码/PIN 入口可用；失败后手动重试；切到其他登录方式、取消和提交后提示消失；100%–250% DPI，以及不同显示器之间的变化。已加载的旧 DLL 可能需注销或重启后才会使用新文件。
