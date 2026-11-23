# 锁屏立即触发失败的诊断取证

本文件最初对应诊断提交 `292cb0e`。后续已在开发电脑捕获到锁定通知使认证版本失效的真实记录，
并拆分录入与认证版本；修复内容和待实机验收项目见 [生命周期修复记录](LOCK_SESSION_LIFECYCLE.md)。
以下取证方法仍适用，但不能再把修复构建中的锁定通知等同于认证版本递增。

## 在复现设备上操作

1. 使用本轮安装包更新原安装目录，使 Broker 服务实际运行新二进制。仅替换或启动 Console EXE 不会更新服务中的诊断。
2. Win+L 后立即触发识别，重现 2～3 次；通过正常密码/PIN 或已可用的方式回到桌面。
3. 再做 2 次对照：锁屏后等待约 3～5 秒再触发。记录每次大概的本地时间及成功/失败。
4. 尽快以管理员身份运行 Console，在日志页导出诊断。完整事件属于现有管理员诊断权限；普通用户导出不会含这些详细记录。
5. 提供导出的 `FaceLogin3-diagnostics.json` 和上述时间/结果。不要清空日志，不需要改活体、模型、账户密码或系统策略。

完整原始记录位于 `<安装目录>\data\private\logs\broker.jsonl`，轮转副本为 `broker.jsonl.1`。
如诊断导出只剩最近 100 条、缺少复现片段，可以用管理员权限另行收集这两个文件。
UI 提示是否仍出现不是本轮诊断交付的通过标准；本轮目的是记录真实失败顺序。

## 新事件

| 事件 | 含义 |
| --- | --- |
| session.notification | Broker 接收到的 WTS 会话通知及版本变化 |
| auth.contextStarted | 认证已校验请求/场景，开始建立上下文 |
| auth.contextBound | 已解析并绑定账户归属，仅记录是否有账户，不记录身份 |
| auth.contextInvalidated | 上下文失效的检查位置及具体原因 |

每条记录已有 UTC `timestamp`（秒精度）与 `time`（GetTickCount64 毫秒）。
会话通知增加 `receivedTick`，在服务回调获取 Broker 互斥锁之前取值，并记录版本实际递增的 `epochChangedTick`。
认证记录保留 `startedTick`。即便后续处理/写日志晚到，也能区分接收、版本变化、认证开始与写入时间。
同一 Broker 进程内使用毫秒时钟比较顺序，不用文件行顺序或秒级 UTC 单独判断并发先后。

关联字段包含 `pid`、`session`、`request`、`attempt`、`scenario`、`expectedEpoch`、`observedEpoch`、`elapsedMs`。
`request`、`attempt` 不保证跨进程或重启唯一，必须结合 Broker PID、会话和时间段分析。
通知还记录 `notification` 数字、`previousEpoch` 和 `activeSession`。
修复构建中，`previousEpoch` / `observedEpoch` 表示录入版本，新增
`previousAuthEpoch` / `observedAuthEpoch` 表示认证版本。认证上下文日志显式标记
`epochScope: authentication`；分析时必须比较同一作用域的版本。
常用 WTS 通知：5 登录、6 注销、7 锁定、8 解锁、15（0xF）桌面就绪，1/2 控制台连接/断开，3/4 远程连接/断开。

## 失效原因与阶段

- `invalidSession`：会话编号无效。
- `activeConsoleChanged`：请求所属会话不再是活动控制台。
- `epochChanged`：内部会话版本与开始时不同。
- `ownerQueryFailed`：Windows 账户归属解析或场景约束失败；原始异常继续按原流程返回。
- `ownerChanged`：重新解析得到的归属与初始绑定不同。
- `candidateOwnerMismatch`：识别账户与绑定账户不一致。

`stage` 区分 `bind`、`beforeFrame`、`afterFrame`、`beforeCredentialRead`、`afterCredentialRead`、`beforeCredentialDelivery`。
正常帧不逐帧写日志；仅在上下文建立与失败时写入，以降低低性能设备上的干扰。

重点核对：是否存在认证开始后收到通知 7，版本从 N 变为 N+1，随后同一尝试因 `epochChanged` 失败。
若原因是活动会话或归属变化，则按对应分支继续调查，不能直接认定是迟到锁屏通知。

## 数据边界与验收

新增记录只包含编号、版本、时间、场景、固定阶段与原因代码，不包含用户名、SID、密码、照片或 embedding。
诊断构建使用显式字段白名单；新增日志写入失败不会改变会话处理或认证结果。
日志页为新事件和失效原因提供中/英/韩文案，内部阶段及版本字段保留在导出文件中。
原始日志可能还包含既有的错误与性能信息，分享前可自行查看。

自动检查验证字段白名单、关联值、耗时下溢处理和多语言映射。
这些检查不能证明已复现或修复真实 Windows 锁屏竞争；需以上述设备上的失败/成功对照补充结论。
