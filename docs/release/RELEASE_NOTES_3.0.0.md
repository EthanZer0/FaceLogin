# FaceLogin 3.0.0

> **状态：未签名预览候选（draft prerelease）。不是生产验收版本。**
>
> 当前 GitHub Release 只应发布轻量未签名安装包。完整离线包包含 InsightFace 预训练权重，公开发布前必须完成模型再分发许可审核。

## 版本定位

FaceLogin 3 是独立的 C++20 Windows x64 实现，针对 Windows 10 21H2+/Windows 11。它保留 2.x 的 Credential Provider 使用方式，但重写了身份解析、认证进程边界、凭据存储、Console、安装器和恢复流程。

3.0 源码位于独立历史，远端 `main` 仍是 2.x。发布使用独立分支和 `v3.0.0` 标签，不覆盖 2.x 历史。

## 主要变化

### 身份与凭据

- 以 SID 为稳定键解析 Local、AD、Microsoft Account；Entra 明确拒绝而不是伪装支持。
- 登录/解锁使用 Negotiate 和场景对应的原生凭据打包。
- SQLite 事务存储，账号身份、密码和人脸模板使用 DPAPI 保护。
- 空密码状态显式建模；解密失败不会被当作空密码。
- 解锁绑定当前会话 owner，登录场景才允许跨已录入账号匹配。

### 进程隔离

- Broker 以 LocalSystem 运行，是唯一数据库读者/写者和凭据释放者。
- Vision 使用受限令牌、随机 SID、私有桌面和 kill-on-close Job，只接收只读像素。
- Capture 使用独立设备宿主，保留 SYSTEM 身份但移除权限；模型进程不直接打开摄像头。
- Provider 运行在 LogonUI，不加载 ONNX、不打开数据库。
- Auth 管道仅允许 SYSTEM；Management 管道按调用者 SID 和会话授权。

### 人脸与活体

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

### 认证生命周期

- 自动登录入口在 `GetCredentialCount` 和 `GetSerialization` 两处补齐 claim，避免 LogonUI 先请求序列化时不启动自动识别；该回调顺序仍需真实冷启动复测。

- 20 秒认证总预算，进度 ACK、Worker 宽限和终态 ACK 有独立边界。
- `AttemptFailed` + `AttemptResultAck` 终态协议；断管不会被伪装成识别超时。
- 活体失败立即停止 Capture，等待用户按键重新开始。
- 会话锁定/注销/切换会立即使 enrollment 和认证失效。

## 发布资产

公开草案应只包含：

```text
FaceLogin3Setup-lite-dev-unsigned.exe
SHA256SUMS.txt
binaries.json
```

完整包：

```text
FaceLogin3Setup-full-dev-unsigned.exe
```

**暂不作为公开 Release 资产**，直到预训练权重和 liveness addon 的分发许可完成审核。

## 验证状态

- 当前构建由 `scripts/build.ps1` 生成，原生测试和前端测试在发布工作流中执行。
- 前端：`npm test` 与 `npm run build`。
- 真实 Windows 登录、锁屏、摄像头、活体、安装回滚和 DPI 仍未完成；详见 `../../validation/acceptance.json`。
- 当前安装包未签名；代码签名证书尚未提供。
- 2.x 与 3.0 历史独立，发布是独立分支/标签，不是对 `main` 的 force-push。

## 已知限制

1. **模型许可**：InsightFace buffalo_l/antelopev2 权重使用上游非商业研究条款；liveness addon 没有明确上游 LICENSE。公开分发完整包前必须取得权利确认。
2. **代码签名**：未签名安装包可能显示未知发布者或触发 SmartScreen；不能宣称已通过 SAC。
3. **真实验收**：自动测试不替代真实 Windows 账户、AD、MSA、锁屏、摄像头和安装回滚测试。
4. **模型精度/活体**：当前阈值不是经认证的 FAR/FRR 标定；照片、屏幕回放、视频回放的抵抗能力仍需独立测试。
5. **进程边界**：Capture 是受信任设备宿主，保留 SYSTEM 身份但移除 privilege；不是文件系统沙箱。
6. **GPU**：当前仅 CPU 执行提供程序；没有 GPU 加速承诺。
7. **版本历史**：3.0 是独立重写，不能按普通快进方式合并到 2.x `main`。

## 安装

1. 保留可用的 Windows 密码/PIN。
2. 以管理员运行轻量安装包。
3. 安装 Broker 服务但从不在安装阶段自动启用 Provider。
4. 使用 Console 录入并验证账户。
5. 明确选择启用人脸登录，再测试锁屏和重启。
6. 出问题时使用 `FaceLoginDeploy.exe recover` 恢复旧 Provider/服务。

## 相关文档

- `RELEASING.md`
- `../architecture/PROCESS_CHAIN_GRAPH.md`
- `../architecture/overview.md`
- `../testing/guide.md`
- `THIRD_PARTY.md`
- `../../validation/acceptance.json`
