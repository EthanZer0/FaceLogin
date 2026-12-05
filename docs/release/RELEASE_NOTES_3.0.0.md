# FaceLogin 3.0.0

> **版本定位**：**完全重写**，不是 2.x 的增量升级
>
> **版本线**：从 `8ad27ea` 开始的独立 3.0 代码线
> **发布分支**：`dev-3.0.0`
> **平台**：Windows 10 21H2+ / Windows 11，x64
> **发布类型**：未签名预览候选

---

## 🌐 English Summary

FaceLogin 3.0 is a **complete, independent C++20 rewrite** — not an incremental upgrade of 2.x. It is built on a new source line with a separate process model, IPC protocol, DPAPI-protected SQLite storage, Credential Provider and WebView2 Console. It introduces SID-based Local/AD/Microsoft Account handling, a LocalSystem Broker with restricted Vision and Capture processes, resident model mode, bundled buffalo_l/antelopev2 models, and a recovery-aware installer. This draft is unsigned and the full installer contains third-party model weights; review the notes below before publishing.

---

## 🔄 完全重写，而不是 2.x 的增量升级

FaceLogin 3.0 不是 2.x 的功能叠加、界面换皮或补丁版本，而是一次从底层到交互层的**完全重写**。它保留“通过 Windows 凭据提供程序完成人脸登录/解锁”的产品目标，但应用代码、进程边界和运行路径都是新的：

- **独立源码线**：从 `8ad27ea` 开始独立开发，不以 2.x 的 Credential Provider、Broker 或 Console 实现作为升级基础。
- **全新进程模型**：LocalSystem Broker、受限 Vision、独立 Capture 宿主、LogonUI Provider 和非提权 Console 各自隔离，进程之间只通过受控 IPC 通信。
- **全新协议与存储**：认证/管理管道、显式终态 ACK、统一认证预算、DPAPI 保护的 SQLite 账户与人脸模板，均不是 2.x 的 `users.dat` 路径。
- **全新 Provider 与 Console**：登录磁贴、锁屏状态、按键触发、冷启动自动入口和 Vue/WebView2 Console 全部按 3.0 的进程模型重新实现。
- **不兼容 2.x 数据**：3.0 不读取、不迁移 2.x 的 `users.dat`、账户或人脸模板；2.x 及更早版本会被安装器明确拦截，要求先卸载并重启。

因此，3.0 的发布重点不是逐条修补 2.x，而是新的安全边界、认证协议和运行模型。

---

## ✨ 新功能

### 独立进程与凭据边界

- Broker 以 LocalSystem 运行，是唯一数据库读者、写者和凭据释放者。
- Vision 使用受限令牌、随机 SID、私有桌面和 kill-on-close Job，只接收只读像素。
- Capture 使用独立设备宿主，保留 SYSTEM 身份但移除 privilege；模型进程不直接打开摄像头。
- Provider 运行在 LogonUI，不加载 ONNX、不打开数据库。
- Auth 管道仅允许 SYSTEM；Management 管道按调用者 SID 和会话授权。

### 身份与凭据

- 以 SID 为稳定键解析 Local、AD、Microsoft Account；Entra 明确拒绝而不是伪装支持。
- 登录/解锁使用 Negotiate 和场景对应的原生凭据打包。
- SQLite 事务存储，账号身份、密码和人脸模板使用 DPAPI 保护。
- 空密码状态显式建模；解密失败不会被当作空密码。
- 解锁绑定当前会话 owner，登录场景才允许跨已录入账号匹配。

### 人脸、活体与模型

- MF/DirectShow 采集，SCRFD 检测，ArcFace 五点对齐和 512 维归一化。
- buffalo_l 与 antelopev2 模型包，模型清单和 SHA-256 校验。
- 质量门控、两帧一致性、跨账户 margin 和活体检查。
- InsightFace 80×80 RGB liveness addon；默认阈值 0.8，可在 Console 调整。
- 支持关闭、眨眼、被动活体；不可用的模型模式在 Broker 和 Console 同时拒绝。
- 完整常驻模式只保持 Vision 模型进程，不保持摄像头；Capture 仍在每次认证时启动。

### Console、安装与恢复

- Vue/WebView2 Console：录入预览、人脸管理、设置、诊断和多语言。
- 非提权 Console；设置和部署通过独立管理员流程。
- 首次安装、升级、移动安装目录、覆盖安装和旧版 Provider 恢复。
- Console 可确认修复被移动的安装目录。
- 安装器支持轻量包和自带模型完整包；卸载保留用户数据。

---

## 🚀 优化

### 认证生命周期

- 20 秒认证总预算，进度 ACK、Worker 宽限和终态 ACK 有独立边界。
- `AttemptFailed` + `AttemptResultAck` 终态协议；断管不会被伪装成识别超时。
- 活体失败立即停止 Capture，等待用户按键重新开始。
- 会话锁定/注销/切换会立即使 enrollment 和认证失效。
- 自动登录入口在 `GetCredentialCount` 和 `GetSerialization` 两处补齐 claim，避免 LogonUI 先请求序列化时不启动自动识别。

### 交互与常驻

- 默认人脸磁贴、按键触发识别、活体失败短提示和按键重试。
- 完整常驻模式减少模型重复加载；普通模式保持按次启动的低内存行为。
- Console 采用紧凑布局和统一控件，支持高 DPI、三语言和窄窗口。
- 统一使用绿色取景框头像品牌图标，覆盖 Console、服务程序、部署工具和安装器。

---

## 🐛 修复

- 修复活体失败被显示成“识别超时”的终态竞态。
- 修复管道断开被错误归类为识别超时的问题。
- 修复识别刚开始时“识别成功/多脸”提示闪烁。
- 修复常驻 Vision 空闲超时退出、会话收尾异常和管理管道阻塞。
- 修复 Console 旧 Web 资源残留、初始化提示重复和模型状态提示错误。

---

## 📝 升级说明

- **3.0 是完全重写版本，不是 2.x 的原地升级。** 它使用独立源码历史和发布分支 `dev-3.0.0`，不覆盖 2.x `main`。
- 安装器支持从旧 3.0 构建升级和迁移；旧 3.0 的 `data/private/accounts.sqlite`、模型、日志和恢复备份会保留。
- **FaceLogin 2.x 及更早版本会被 3.0 安装程序拒绝安装**。安装器检测旧 `HKLM\SOFTWARE\FaceLogin`、旧 Provider 和旧 `FaceLoginService`；请先完整卸载旧版并重启 Windows，再安装 3.0。
- 2.x 的 `users.dat`、账户和已录入人脸不会自动迁移，安装 3.0 后需要重新录入；升级前保留密码/PIN 和可恢复备份。卸载 3.0 保留其数据目录。
- 完整包包含 buffalo_l 与 antelopev2 权重；轻量包复用本机已有模型或单独导入模型包。
- 当前默认 CPU 推理，不含 GPU 执行承诺。

---

## ⚠️ 说明

- 安装包**未签名**，Windows 可能显示未知发布者或 SmartScreen 提示。
- 自动测试覆盖原生认证/序列化、协议、存储、安装与前端交互；真实 Windows 登录、锁屏、摄像头、活体、回滚和 DPI 验收仍以 `validation/acceptance.json` 为准。
- 完整安装包包含 InsightFace 预训练权重和 liveness addon；公开下载前请确认上游模型再分发条款。
- 3.0 是预览候选版本，不建议在没有密码/PIN 恢复手段的生产设备上直接启用。

## 下载

- `FaceLogin3Setup.exe`：完整离线安装包（推荐，内置模型）
- `FaceLogin3Setup-lite.exe`：轻量安装包（复用/导入模型）
- `SHA256SUMS.txt`：安装包校验和
- `binaries.json`：构建二进制与签名状态清单

## 相关文档

- `docs/release/RELEASING.md`
- `docs/architecture/overview.md`
- `docs/architecture/PROCESS_CHAIN_GRAPH.md`
- `docs/testing/guide.md`
- `THIRD_PARTY.md`
- `validation/acceptance.json`
