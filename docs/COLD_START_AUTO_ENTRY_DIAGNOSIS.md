# 冷启动自动识别不触发：日志诊断（2026-12-05）

诊断输入：`C:\Users\Lin\Downloads\broker (5).jsonl`（2061 行）。该文件来自另一台电脑，包含多次构建/测试的记录，不能把历史 `auth.autoClaim` 当成当前 Provider 的 claim 日志。

## 结论

这次不是 Broker 完全没建立自动入口，也不是模型/摄像头失败。日志显示：

```text
2026-12-05T06:14:57Z  loginEntry.bootEvidence
  bootType=1, coldBoot=true, generation=90, reason=power-resume, session=2
2026-12-05T06:14:58Z  auth.contextStarted
  scenario=1, session=2
2026-12-05T06:15:02Z  auth.performance
  providerStart.automatic=false
  selectedToTaskMs=4750
  outcome=accepted
```

本次是 **手动按键** 启动的认证：

- Broker 已创建并保持 generation 90；
- Provider 在约 4.75 秒后才开始任务，说明不是自动入口启动；
- 认证过程本身成功，耗时约 3.75 秒，最后完成 `loginEntry.completed`。

因此问题落在 **Provider 的自动入口回调时序**，不是 Broker 的启动记录、模型或摄像头链路。

## 为什么会出现“有时自动、有时要按键”

当前 `src/provider/provider.cpp` 的关键路径是：

1. `GetCredentialCount()` 发现当前 login-entry pending，返回 `pbAutoLogonWithDefault=TRUE`；
2. LogonUI 按 Win32 契约可以**立即调用默认磁贴的 `GetSerialization()`**，不保证先调用 `SetSelected()` 或 `Advise()`；
3. 旧路径中，`GetSerialization()` 只有 `automatic_` 已为 true 才调用 `SetSelected/StartAutomatic`；但自动 claim 只发生在 `Advise()`/`SetSelected()`；
4. 如果 `GetSerialization()` 先到，`automatic_` 仍为 false，随后 `if (!selected_ || !advised_) return S_OK;` 直接返回“尚无凭据”，自动尝试没有启动；
5. 用户按键后，`SetSelected`/`Advise` 已经发生，手动 `StartTask()` 正常工作。

LogonUI 的回调顺序在不同启动、重枚举和版本之间可能变化，所以表现为间歇性：

- 先 `SetSelected/Advise`：自动 claim 成功，自动识别；
- 先 `GetSerialization`：当前路径可能丢掉自动尝试，只能按键。

本次日志没有 Provider 侧的 claim 记录；当前代码的 `EnsureAutomaticClaim()` 是直接读写 `loginEntry` 注册表，不存在每 次 claim 的 Broker `auth.autoClaim` 日志，因此不能仅凭 `auth.autoClaim` 缺失判断 claim 失败。

## 本次日志中的启动类型

本次事件是 `reason=power-resume`、`bootType=1`，不是 `reason=service-start`、`BootType=0` 的完整启动：

- 如果用户实际执行的是 **睡眠/休眠恢复**，Provider 进入 lock/unlock 或 logon 路径的时序与完整关机不同；
- 如果用户执行的是 **Fast Startup 关机**，事件仍可能以 `power-resume`/`BootType=1` 出现；
- `BootType=1` 在当前产品代码中按 Fast Startup 处理并创建入口，但微软没有在公开 API 契约中把 Event 27 的 `0/1/2` 数值固定成这三个枚举；真实机器上应继续记录实际 Event 27 和 LogonUI scenario。

这次日志的 `scenario=1` 是 `CPUS_LOGON`，所以 Provider 不应该因为“解锁场景”而跳过入口；本次确实是自动入口时序问题。

## 已做的修复

当前 Provider 增加两处 claim 入口：

- `GetCredentialCount()`：在返回 `pbAutoLogonWithDefault=TRUE` 之前先 `RefreshLoginEntry()` + `EnsureAutomaticClaim()`；
- `GetSerialization()`：进入函数先再次刷新并 claim，确保 LogonUI 的“先序列化”路径也能得到一次性授权。

同时保留：

- `StartAutomatic()` 在 `selected_/advised_` 尚未就绪时不消费一次性 `automatic_`；
- `GetSerialization()` 的 `automatic_` 分支会调用 `SetSelected()`，再尝试启动；
- `advised_` 仍未就绪时只返回“尚无凭据”，等 `Advise` 后启动。

这避免了本次日志中的“Provider 已被告知自动入口，但 GetSerialization 先到导致自动任务丢失”。

## 仍需实机验证

本轮只完成构建、单元测试和安装验证，不能宣称真实冷启动已修复：

1. 完整关机（关闭 Fast Startup）开机；
2. Fast Startup 关机；
3. 睡眠恢复；
4. 休眠恢复；
5. 注销回到登录；
6. 上述每种情况下分别记录 Kernel-Boot Event 27、Broker generation、Provider 首个回调、`providerStart.automatic` 和最终登录结果。

历史提交 `5b71a76` 曾用 `entrySurface` 支持“无 SetSelected 的自动入口”，但随后因冷启动空白凭据界面被 `2d89095` 回退。当前修复没有重新启用整套 entrySurface，而是先补齐 claim；如果实机仍出现空白磁贴，应恢复更完整的授权界面状态机，不能只扩大 `selected_` 的含义。

## 相关代码位置

```text
src/provider/provider.cpp  GetSerialization / GetCredentialCount
src/provider/provider.cpp  RefreshLoginEntry / EnsureAutomaticClaim / StartAutomatic
src/broker/broker.cpp     RefreshBootEvidence / SessionChanged
src/core/login_entry.cpp   TryClaim / Begin / IsPending
```

参考文档：

- [冷启动流程图谱](COLD_START_FLOW_MAP.md)
- [微软 GetCredentialCount](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovider-getcredentialcount)
- [微软 GetSerialization](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovidercredential-getserialization)
