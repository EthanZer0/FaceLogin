# FaceLogin 3.0 冷启动自动识别：完整流程图谱

本文按当前 `codex/rewrite-v3` 工作区实现梳理 FaceLogin 3.0 从 Windows 启动到人脸验证、Windows 凭据提交和登录结果回报的链路。重点标出各组件间的依赖、状态归属、成功/失败分支，以及微软接口文档能确认和不能确认的部分。

## 结论先行

1. FaceLogin 不靠 Console 开机自启动来触发锁屏识别。系统服务 `FaceLoginBroker3` 自动启动，Credential Provider 被 LogonUI 加载，两者通过受限命名管道联动。
2. Broker 通过 Kernel-Boot Event 27 的 `BootType`、启动记录去重和 Console session 是否可用，创建一次性 `login-entry generation`。这个 generation 是“本次开机/注销登录入口可自动尝试”的资格，不是认证过程中用来防止会话串线的 `SessionEpoch`。
3. `coldBootAuto` 目前同时控制“开机入口”和“活动 Console session 注销后重新登录入口”。
4. 微软明确规定：`GetCredentialCount` 返回 `pbAutoLogonWithDefault=TRUE` 时，LogonUI 会立即对默认磁贴调用 `GetSerialization`。代码不能假定先收到 `SetSelected`。当前源码仍是 `2d89095` 回退后的版本，**不包含**完整 `entrySurface` 方案；2026-12-05 的最小修复是在 `GetCredentialCount` 和 `GetSerialization` 两处先刷新并 claim login-entry，仍在等待真实冷启动验收。详见 [冷启动自动入口诊断](COLD_START_AUTO_ENTRY_DIAGNOSIS.md)。
5. 识别成功不等于 Windows 登录成功：FaceLogin 只负责输出身份凭据序列化；Windows/LSA 仍做最终认证和策略检查。结果再由 `ReportResult` 回传给 Broker。
6. 代码把 `BootType=0/1` 视为可创建自动登录入口、`2` 视为休眠恢复而不创建。微软公开资料能确认 Fast Startup 是混合休眠启动、Restart 是完整启动循环，但我们没有找到微软将 Kernel-Boot Event 27 数值 `0/1/2` 明确定义为这些枚举值的公开 API 契约。因此这些数字映射应视为当前产品实现依据，需继续用受支持 Windows 版本上的事件样本验证，不能把它描述成稳定的 Win32 保证。

## 1. 组件关系图

```mermaid
flowchart LR
    subgraph OS[Windows 启动与登录]
      K[Kernel-Boot / Event 27]
      SCM[SCM / 服务控制管理器]
      WL[Winlogon]
      LU[LogonUI 安全桌面]
      LSA[LSA / 本机认证包]
      K --> SCM
      SCM --> WL --> LU
      LU --> LSA
    end

    subgraph CP[登录凭据侧 / LogonUI 进程内]
      P[FaceLoginCredentialProvider.dll\nProvider]
      C[Credential\n磁贴回调与显示]
      A[AttemptRunner\n异步认证客户端]
      S[StatusSurface\n动画覆盖层 / 原生回退]
      P --> C
      C --> A
      C --> S
    end

    subgraph BR[FaceLoginBroker3 / LocalSystem]
      B[Broker]
      E[Boot evidence\nEvent 27 + LastKernelBootRecord]
      G[LoginEntry registry state\ngeneration / session / active / one-shot claim]
      DB[(SQLite + DPAPI\n账户、人脸模板、凭据)]
      AP[认证管道\nSYSTEM only / 不接受远程客户端]
      MP[管理管道\nConsole / Deploy]
      E --> G
      B --> E
      B --> G
      B --> DB
      B --> AP
      B --> MP
    end

    subgraph V[受限推理与摄像头子进程]
      CAP[FaceLoginCapture\n摄像头帧]
      VIS[FaceLoginVision\n检测、对齐、embedding、活体]
      CAP --> VIS
    end

    LU --> P
    P <-->|ClaimAutomaticAttempt / BeginAuthentication\nProgress ACK / AuthenticationResult| AP
    P -->|CredPack / Kerberos 登录结构| LU
    LU -->|认证结果| P
    P -->|SubmissionResult| AP
    B -->|启动并监督 Worker / Capture| VIS
    B -->|启动并监督 Capture| CAP
```

### 安全与数据边界

- Broker 是唯一读取账户库并释放已加密账户凭据的组件。Vision 不读取账户库、不接触密码，也不决定是否提交凭据。
- Credential Provider 只在经过认证的 SYSTEM 管道上提交认证请求；Broker 校验请求 session、活动 Console session、登录场景及当前用户归属。
- 摄像头 Capture 和 Vision 是 Broker 管理的受限子进程。人脸识别结果先返回 Broker，Broker 完成人脸匹配、所有者检查和连续帧判定后才读取密码。
- Console 管理管道不是认证管道；Console 页面不直接读写凭据数据库。

## 2. Windows 启动证据与一次性入口

### 2.1 Broker 服务启动顺序

安装部署把 `FaceLoginBroker3` 配置为 `SERVICE_AUTO_START`。ServiceMain 的当前顺序是：

1. 注册 `RegisterServiceCtrlHandlerExW` 回调。
2. 报告 `SERVICE_START_PENDING`。
3. 创建 Broker，将全局 `activeBroker` 指向实例。
4. 调用 `Broker::InitializeLoginEntry()`，立即查询启动证据。
5. 报告 `SERVICE_RUNNING`；此时状态才声明接受 `SERVICE_CONTROL_SESSIONCHANGE` 和 `SERVICE_CONTROL_POWEREVENT`。
6. 进入 `Broker::Run()`：创建认证/管理管道，启动常驻模型维护线程，然后在认证管道上服务请求。

对应代码：`src/deploy/main.cpp` 服务配置；`src/broker/main.cpp` ServiceMain 与 Control；`src/broker/broker.cpp` 初始化、启动证据和 Run。

### 2.2 Event 27 判定与去重

`QueryLatestKernelBootEvidence()` 用 Windows Event Log API 查询 `System` 日志中最新的 `Microsoft-Windows-Kernel-Boot / EventID 27`，从 XML 读取 `EventRecordID` 和 `BootType`。`RefreshBootEvidence()` 再按当前代码执行：

```mermaid
flowchart TD
    A[InitializeLoginEntry / SessionLogon / PowerResume] --> B{能读取 Event 27?}
    B -->|否| X[记录错误\n不创建入口]
    B -->|是| C[解析 EventRecordID + BootType]
    C --> D{BootType 属于 0 或 1?\n当前代码映射 full / fast-startup}
    D -->|否：例如 2 或未知| E[记录新 record ID\n不创建开机入口]
    D -->|是| F{active Console session 可用且匹配?}
    F -->|否| P[记录 pending\n等待 WTS_SESSION_LOGON 再检查]
    F -->|是| G{RecordID 已处理?}
    G -->|是| H[observed=false\n同一启动不重复建入口]
    G -->|否| I[持久化 LastKernelBootRecord]
    I --> J{是否首次建立基线?}
    J -->|是| K[seeded=true\n只建基线，不自动识别]
    J -->|否| L{coldBootAuto 开启?}
    L -->|否| M[记录开机证据\n不创建入口]
    L -->|是| N[login_entry::Begin(session, record)]
    N --> O[生成/复用 generation\nactive=true]
```

关键规则：

- **首次基线不触发**：`LastKernelBootRecord==0` 时只记录当前 EventRecordID，不因刚安装/刚启用功能而意外开启自动尝试。
- **服务重启不重复触发**：相同 EventRecordID 会被去重；power resume 或服务重新初始化不会对同一次系统启动反复创建 generation。
- **session 尚未就绪时延后**：如果认定该事件可触发，但活动 Console session 仍为 `MAXDWORD` 或未匹配，记录 pending，不落已处理 record；活动 Console `WTS_SESSION_LOGON` 后重新查询。
- **注销登录是并行入口**：活动 Console 收到 `WTS_SESSION_LOGOFF` 且 `coldBootAuto=true` 时，直接 `Begin(session, 0)` 创建另一种登录入口，`bootRecord=0`。因此设置名称虽然叫“开机自动识别”，实现上也覆盖注销后的自动识别。
- **桌面就绪/解锁关闭入口**：Broker 在 `WTS_SESSION_DESKTOP_READY` 或 `WTS_SESSION_UNLOCK` 时调用 `login_entry::Complete(session)`，将对应入口置为 inactive。
- **休眠恢复不等于开机入口**：PowerResume 会重新检查 Event 27，但当前实现只有 `FullStartup` 与 `FastStartup` 进入创建分支。系统真正常规休眠恢复映射为其他/未知类型时，不应生成 cold-start 入口。

### 2.3 “冷启动”名称的边界

Windows Fast Startup 关机时会注销用户，再把 kernel/session 0 与驱动状态写入休眠文件；下次看起来像关机开机，但内核状态通过混合休眠恢复。Windows Restart 则执行完整启动循环。FaceLogin 的 `coldBoot` 日志字段把完整启动与 Fast Startup 都视为可触发入口，所以它表达的是“新登录入口启动”，不严格等于硬件完全断电后的 traditional cold boot。[微软系统电源状态说明](https://learn.microsoft.com/en-us/windows/win32/power/system-power-states)；[微软 Fast Startup 说明](https://learn.microsoft.com/en-us/troubleshoot/windows-client/setup-upgrade-and-drivers/fast-startup-causes-system-hibernation-shutdown-fail)

**证据限制：** Event 27/`BootType` 的读取结构来自项目代码；微软公开电源资料说明 Fast Startup、完整 Restart 和休眠行为，但未发现公开 Win32 契约承诺 `BootType` 数值映射。当前对 0/1/2 的解释是项目定义并结合本机事件验证的判断，未来应在目标 Windows 版本上积累正反样本；遇到 unknown 应保持不自动触发。

## 3. LoginEntry generation 状态机

```mermaid
stateDiagram-v2
    [*] --> NoEntry
    NoEntry --> PendingClaim: Begin(session, bootRecord)\nactive=true; generation++
    PendingClaim --> PendingClaim: 相同 active/session/bootRecord\n复用 generation
    PendingClaim --> Claimed: TryClaim(generation, session)\nautoAttemptGeneration=generation
    Claimed --> Running: Broker 返回 allowed=true\nProvider Started()
    Running --> EntryDone: DESKTOP_READY / UNLOCK\nComplete(session); active=false
    PendingClaim --> EntryDone: 入口完成或用户明确取消
    Claimed --> EntryDone: 用户明确取消选中\n本地 revocation++，不重试本入口
    PendingClaim --> NoEntry: 入口 generation/session 改变
    Running --> NoEntry: generation/session 改变\n旧尝试取消并清理凭据
```

Registry 的入口字段位于 `HKLM\\SOFTWARE\\FaceLogin3\\LoginEntry`：

| 字段 | 用途 |
|---|---|
| `LoginEntryGeneration` | 当前登录入口版本，Provider 用它丢弃旧异步结果 |
| `AutoAttemptGeneration` | 记录哪个 generation 已经被一次性领取 |
| `LoginEntrySession` | 入口所属 Windows session |
| `LoginEntryBootRecord` | 入口源自哪个 Kernel-Boot 记录；注销入口为 0 |
| `LoginEntryActive` | 此入口是否仍有效 |
| `LastKernelBootRecord` | 去重以及首次基线 |

`login_entry::TryClaim()` 在全局命名 Mutex 下检查 active、generation、session，并只允许同一代领取一次。Provider 本地还有 `claimTried/armed/automaticAttempt` 状态用于避免重复 RPC 和重复启动；两层分别防止跨进程竞争和单个 Credential 重复启动。

## 4. LogonUI / Credential Provider 回调与无选择自动登录

### 4.1 回调主图

```mermaid
flowchart TD
    A[LogonUI: SetUsageScenario] --> B[Provider 创建 Credential\nRefreshLoginEntry 绑定 generation / session / scenario]
    A --> C[Provider::Advise\n绑定 provider-level CredentialsChanged]
    B --> D[GetCredentialCount\n返回 tile count / default index / autoLogon]
    D --> E[GetCredentialAt(0)\n返回 Credential]
    E --> F[Credential::Advise\n绑定字段和窗口更新事件]
    F --> G[RefreshLoginEntry + EnsureAutomaticClaim]
    G --> H[Broker ClaimAutomaticAttempt\n校验设置、SYSTEM peer、session、active console、generation]
    H --> I{allowed?}
    I -->|是| J[armed=true]
    I -->|否| K[本代不自动启动\n默认凭据/手动键触发仍可用]
    J --> L[Credential::Advise 调用 StartAutomatic]
    L --> M[StartTask 成功\n自动任务/claim 已授权]
    M --> N[AttemptRunner 异步 BeginAuthentication]

    D --> O{autoLogon=TRUE?}
    O -->|是| P[LogonUI 立即对默认 tile 调用 GetSerialization\n不保证此前调用 SetSelected]
    O -->|否| Q[等待 LogonUI 选择 tile]
    Q --> R[SetSelected\n刷新入口、claim、StartInput、PublishUi]
    R --> S{登录入口允许自动流?}
    S -->|是| L
    S -->|否| T[等待按键触发一次手动识别]
    P --> U{attempt 已授权且当前 selection 未明确撤销?}
    U -->|否/未就绪| V[返回 NO_CREDENTIAL_NOT_FINISHED\n不交付密码]
    U -->|是| W[尚未 Ready 时不交付\nReady 后消费一次凭据]
    N --> X[Broker 认证：校验 session/owner/epoch\nCapture + Vision + 双帧匹配]
    X -->|失败| Y[AttemptFailed\n本地提示，可按键重试]
    X -->|成功| Z[AuthenticationResult\nProvider 校验后进入 Ready]
    Z --> AA[Dispatch 显示 Verified hold\n到期后 CredentialsChanged]
    AA --> AB[LogonUI 重新枚举\nGetCredentialCount / GetCredentialAt]
    AB --> AC[GetSerialization 消费 Ready\nCredPack + 返回给 Winlogon]
    AC --> AD[LSA 最终认证]
    AD --> AE[ReportResult -> SubmissionResult]
    M --> AF[自动入口可显示状态\nselection Unknown 也允许 surface]
    AF -.明示切换撤销.-> AG[SetDeselected\nrevocation++ / cancel / 禁止旧结果提交]
```

**回调顺序说明：** 图示表达的是依赖关系，不保证 `GetCredentialCount`、Credential `Advise`、自动 `GetSerialization` 和 `SetSelected` 永远按图从上到下发生。系统可在没有 `SetSelected` 的情况下自动请求序列化；如果请求到达时尚未授权或尚未 Ready，Provider 返回“尚无凭据”，不释放密码。Credential `Advise` 完成 Broker claim 后启动自动任务；Ready 后再用 `CredentialsChanged` 触发重枚举和最终序列化。`GetCredentialCount` 在已产生 pending generation、但尚未完成 claim 时可能把 auto flag 作为请求意图返回；当前最小修复会在返回 auto flag 前先 claim，实际 Begin/凭据消费仍受 claim、selected/advised、phase、activation 与一次性 result gate 限制。

### 4.2 微软接口契约核对

- `GetCredentialCount` 的 `pbAutoLogonWithDefault=TRUE` 语义是 LogonUI/Credential UI **立即调用默认 tile 的 `GetSerialization`**。这会形成“自动启动时先请求序列化，tile 还未 Selected”的合法路径。[微软 GetCredentialCount 文档](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovider-getcredentialcount)
- `SetSelected` 是“凭据被选择时”的回调，`pbAutoLogon` 决定这次选择是否立即尝试登录；它不是 `GetCredentialCount` 自动登录路径的前置条件。[微软 SetSelected 文档](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovidercredential-setselected)
- `GetSerialization` 对 `CPUS_LOGON` / `CPUS_UNLOCK_WORKSTATION` 要返回传给 Winlogon 并最终送到 LSA 的二进制凭据结构。[微软 GetSerialization 文档](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovidercredential-getserialization)
- Windows 10 起 `CPUS_LOGON` 与 `CPUS_UNLOCK_WORKSTATION` 在一些情形合并，但策略、OS、console/remote 等因素仍会影响 LogonUI 传入哪个 scenario。Provider 必须按传入 scenario 序列化，不能由“这是开机”自行猜测。[微软 CPUS 文档](https://learn.microsoft.com/en-us/windows/desktop/api/credentialprovider/ne-credentialprovider-credential_provider_usage_scenario)
- `CredentialsChanged` 会触发重新枚举；微软建议将其用于自动登录或凭据数量变化，而普通字段/UI 更新用 `ICredentialProviderCredentialEvents2`。当前实现只在 Ready 后通知重枚举，动画/状态更新由 Credential Events/StatusSurface 承担，方向符合文档建议。[微软 CredentialsChanged 文档](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialproviderevents-credentialschanged)

### 4.3 最近“空白凭据界面”的根因如何落在此图上

此前实机的事件序列是：Provider 在没有 `SetSelected` 的情况下领取 generation 并开始自动识别，LogonUI 随后直接调用 `GetSerialization`。旧逻辑把 `selected_==false` 同时当作“不能画界面”和“不能交付 Ready 凭据”，所以 tile 原生字段与动画都被隐藏；这与识别是否已经运行是两回事。

历史修复 `5b71a76` 曾引入 `entrySurface` / `UseSurface` / `CanSubmit`，让自动路径在没有 `SetSelected` 时显示并提交。但该修复随后因冷启动出现空白凭据界面，在 `2d89095` 被整体回退；当前源码没有这些符号。2026-12-05 只加入了更小的 claim 补齐，**不应把本节当作当前行为**。若要重新启用完整 `entrySurface`，必须先复现并解决空白磁贴问题，再用真实冷启动验证。

## 5. 人脸识别与凭据提交链

```mermaid
flowchart TD
    A[AttemptRunner 启动后台认证线程] --> B[连接 FaceLogin3.Auth\n发送 BeginAuthentication]
    B --> C[Broker 验证 SYSTEM peer\nrequest/attempt/session/scenario]
    C --> D[auth.contextStarted / BoundOwner\n绑定 session epoch 与 owner SID]
    D --> E{Console session / owner / epoch 有效?}
    E -->|否| X[AttemptFailed auth.sessionChanged / auth.sessionOwner]
    E -->|是| F{摄像头租约取得?}
    F -->|否| Y[AttemptFailed camera.busy]
    F -->|是| G[发送 preparing\n读取设置/Manifest/匹配模板]
    G --> H{resident Vision 就绪可复用?}
    H -->|是| I[每次尝试启动 Capture\n与 Resident Vision 建立 session]
    H -->|否| J[启动本次 Worker + Capture\n加载模型后分析]
    I --> K[等待帧，持续重查 owner/session epoch]
    J --> K
    K --> L[检测 / 质量 / 五点对齐 / embedding / 活体]
    L --> M{Broker 匹配到当前 owner\n且 live?}
    M -->|否| N[Progress + ACK\n继续取帧]
    N --> K
    M -->|是| O{同一 SID 连续 2 帧?}
    O -->|否| N
    O -->|是| P[停止 Capture/Worker session\n再次验证 owner]
    P --> Q[Broker 读取 identity + DPAPI 密码]
    Q --> R[加密交付 AuthenticationResult]
    R --> S[Provider 解密临时凭据\n按身份类型序列化]
    S --> T[GetSerialization 返回 CPGSR_RETURN_CREDENTIAL_FINISHED]
    T --> U[Winlogon -> LSA 验证账户与系统策略]
    U --> V[Credential::ReportResult(NTSTATUS)]
    V --> W[SubmissionResult -> Broker\nCompleted / Failed]
```

实现上的约束与函数：

1. Provider 的 `AuthenticateWithBroker()` 构造 `BeginAuthentication`，request/attempt ID 相同且带 LogonUI 所在 Windows session/scenario。
2. `Broker::Authenticate()` 从进入认证函数开始计 20 秒总预算，校验客户端为 SYSTEM、管道身份与 session 相符、session 为当前活动 Console；建立当前 session 的 epoch 与 owner SID 绑定，并在每个关键边界重新验证。普通锁屏认证使用已有 owner；真正初次登录时允许仅在 Windows 能证明 session 无 owner 的情况下进入 vacant-owner 登录路径。
3. 认证前抢占摄像头互斥租约，读取模型 Manifest 和兼容模板。常驻配置只预热/复用 Vision 模型，不常驻占用摄像头；实际认证仍按次启动 Capture。
4. Resident 未 ready、已经退出或配置不匹配时会走本次 Worker 路径。Resident 预热不是自动尝试的硬前置条件；这两条流程可并行，因此日志里的 `resident.started` 可能发生在认证开始之后。
5. Broker 每次接收帧后检查会话 epoch；匹配限制到锁屏/登录入口允许的 owner SID；同一 SID 连续两帧且帧 live 才进入 `Verifying`，不能由单帧直接释放凭据。
6. 成功后重新校验 owner，再从 SQLite 读取账户标识和 DPAPI 密码。密码只短暂出现在 Broker 与 Provider 的受保护通信/序列化过程，不进入 Vision。
7. Provider 动态查询 `Negotiate` 包。MSA 用 Provider identity packing；本地/AD 使用 `KERB_INTERACTIVE_UNLOCK_LOGON`，按 CPUS 场景选择 logon/unlock message type。`GetSerialization` 返回后由 Windows 认证；Provider 用 `ReportResult` 的 NTSTATUS 回传接受或拒绝。`CredPackAuthenticationBuffer` 的 Identity Provider flag 会产生 `SEC_WINNT_AUTH_IDENTITY_EX2` 路径，其他常规用户密码路径产生 Kerberos interactive logon buffer。[微软 CredPack 文档](https://learn.microsoft.com/en-us/windows/win32/api/wincred/nf-wincred-credpackauthenticationbufferw)

## 6. 生命周期状态与取消边界

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Preparing: BeginAuthentication
    Preparing --> Capturing: owner/session 已绑定\n租约与模型检查通过
    Capturing --> Verifying: 同一 live 身份连续 2 帧
    Verifying --> ReadyToSubmit: 再验证 owner + 读取凭据
    ReadyToSubmit --> Submitted: AuthenticationResult / GetSerialization
    Submitted --> Completed: ReportResult NTSTATUS >= 0
    Submitted --> Failed: ReportResult NTSTATUS < 0
    Preparing --> Failed: 权限/模型/摄像头失败
    Capturing --> Failed: 超时/IPC/活体/身份变更
    Preparing --> Cancelled: 用户取消/entry revocation
    Capturing --> Cancelled: 用户取消/entry revocation
    ReadyToSubmit --> Cancelled: generation、session 或 activation 变化
```

这里有两套不能混为一谈的“会话”：

| 名称 | 生命周期 | 作用 | 存储/关联 |
|---|---|---|---|
| LoginEntry generation | 开机入口或注销入口，到桌面就绪/解锁/取消 | 授权该入口最多启动一次自动识别；阻止同一入口重复自动触发 | Broker 持久化 Registry generation、session、bootRecord、active；Provider 有本地 claim/selection state |
| Authentication SessionEpoch | 单次 BeginAuthentication 到终态 | 识别期间发现 logoff、owner/session 改变时作废结果，防止旧尝试把凭据交给新用户/新会话 | Broker 的内存态 per Windows session epoch；每个请求还带 request/attempt/session ID |

因此，前面遇到的“会话已变化”属于第二套认证上下文校验；它不是 Kernel Boot 识别失败，也不是 LoginEntry generation 过期。反过来，自动入口成功领取也不能绕过 `SessionEpoch` 和 owner SID 检查。

## 7. 失败/降级路径及可观测事件

| 阶段 | 失败例子 | 代码结果 | 优先看日志 |
|---|---|---|---|
| Kernel boot 查询 | Event Log 查询失败、无 Event 27、XML/字段无效 | 不生成开机入口；session-logon / power-resume 可再试 | `loginEntry.bootEvidence` 的 `reason/ok/error` |
| 入口分类 | 重复 record、baseline、BootType 不在 0/1、开关关闭 | 不启动自动识别 | `loginEntry.bootEvidence` 的 `observed/seeded/coldBoot/bootType` |
| active session 延迟 | 当前 Console session 还是 MAXDWORD/不匹配 | pending，等待 session-logon 重试 | `loginEntry.bootEvidence` 的 `pending/record`，随后 `session.notification` |
| 一次性 claim | Broker 认证管道不可用、账户设置关闭、session 不匹配、同 generation 已领取 | 本代不自动启动；退回默认凭据/手动触发 | Provider `provider.entry/claim`；Broker `auth.autoClaim` |
| Credential 回调时序 | 自动 `GetSerialization` 先于 `SetSelected` | 当前在 `GetCredentialCount`/`GetSerialization` 先 claim；仍需真实冷启动确认 | Provider `provider.started`、`provider.serialization`（不应在已 claim 自动路径出现 `notSelected`） |
| BeginAuthentication | 管道授权、场景、owner SID/session/epoch 失败 | `AttemptFailed`，Provider 显示本地化提示 | `auth.contextStarted/bound/invalidated`、`request.failed`、`auth.terminal` |
| 摄像头/Worker | camera busy、模型损坏、首帧等待、worker/IPC 超时 | 失败终态或 timeout；不会提交凭据 | `auth.workerFailed`（stage、resident、framesReceived、elapsedMs）、`auth.terminal` |
| 识别策略 | 多脸、无匹配、活体拒绝、模型兼容标识不一致 | Progress 继续或明确终止；不读密码 | Provider phase/status；Broker `auth.terminal` |
| LSA 凭据序列化 | Negotiate 查询、账户身份、长度或 CredPack 失败 | `GetSerialization` 不返回凭据，清理临时 Secret 并显示错误 | Provider `provider.serialization=failed` / `ReportResult` 前状态 |
| Windows 认证 | Windows/LSA 拒绝、密码更新、策略限制 | `ReportResult` 返回错误；Broker 收到拒绝 | Provider `provider.report=rejected`；Broker `auth.submissionReported` 中 status/substatus |
| 成功 | LSA 接受 | Windows 登录/解锁；Broker 终结本次尝试 | `provider.report=accepted`、Broker `auth.submissionReported accepted=true` |

**诊断字段关联规则：** 最上游入口以 `recordId -> generation -> session` 串联；Provider `credentialId/attempt` 与 Broker `request/attempt/session` 串联认证；Windows 最终状态通过 `ReportResult` 回报。当前日志时间同时有 UTC timestamp 和进程内 `GetTickCount64`，分析重启前后需用 `timestamp` 排序、同一启动内用 tick 粗测耗时，不能拿 tick 跨重启比较。

## 8. 本次空白界面日志的实际落点

此前一次冷启动的证据序列（本地时间；UTC JSONL 需换算）：

1. `BootType=1`，系统走 Fast Startup 路径；Broker 从 power-resume 事件重新检查 Event 27。
2. 活动 Console session 7，Broker 为该入口创建 generation 35；`auth.autoClaim allowed=true`。
3. Provider PID 44252 收到 entry，自动尝试启动，且当时 `selected=false`。
4. LogonUI 在 `SetSelected` 之前调用 `GetSerialization`，旧代码记录 `provider.serialization reason=notSelected`；与此同时识别仍在进行，所以图案与文本都是被 UI gate 隐藏，而非识别压根没启动。
5. 本次视觉 Worker 随后在首帧阶段超时（当时约 20 秒、`worker.exit=259`）；这与 blank UI 是两条独立故障链。常驻 Vision 模型稍后完成启动，证明它是并行 warm-up，不代表本次认证已经拿到视频帧。

当前 `auth.workerFailed` 记录已加入 `stage/resident/framesReceived/elapsedMs/request/attempt/session`，下次可更精确判断是零帧、首帧慢还是帧后 IPC 失败。旧日志缺少这些字段，所以只能确认“首帧等待阶段 timeout”，不能从现有证据断言摄像头驱动或模型推理是哪一个根因。

## 9. 正确性审查：已确认与仍需验证

### 已由代码与微软 API 契约交叉确认

- 自动登录标志导致直接 `GetSerialization`；当前逻辑不再依赖此前一定 `SetSelected`。
- Windows 最终收到的是 `GetSerialization` 的认证二进制数据，且会按 `CPUS_LOGON` / `CPUS_UNLOCK_WORKSTATION` 将它交给 Winlogon/LSA。
- Provider 的 Ready 通知调用 `CredentialsChanged` 以促使 auto-logon 的 tile 重新枚举；字段文本/状态更新通过 credential events。
- WTS SessionChange 由服务 `HandlerEx` 接收；`dwEventType` 对应 session change 类型，附带 `WTSSESSION_NOTIFICATION` 的 session ID。微软文档还特别指出，服务只有在 logon attempt 前 fully loaded 时才会收到 user logon 通知。[微软 HandlerEx 文档](https://learn.microsoft.com/en-us/windows/win32/api/winsvc/nc-winsvc-lphandler_function_ex)
- Fast Startup 与 Restart 的内核生命周期差异有微软文档说明；重启会进行完整启动周期，Fast Startup 恢复休眠保存的内核 session。

### 需要保留为风险/实机验证项

1. **Kernel Boot 数值映射不是已找到的公开 Win32 稳定契约。** 项目目前根据 Event 27 数字映射到 full/fast/hibernate，且实际日志有 `BootType=1` 样本；应验证 Windows 10 21H2 到 Windows 11 各版本、正常 Restart、Start Menu Shut down+Fast Startup、完整关机、Hibernate resume、异常断电/dirty boot。未知类型必须不自动触发。
2. **ServiceMain 初次探测与接受 SESSIONCHANGE 的微小窗口。** 当前 `InitializeLoginEntry()` 在 `Publish(SERVICE_RUNNING)` 之前执行，而代码只有在 RUNNING 状态才把 `SERVICE_ACCEPT_SESSIONCHANGE` 报给 SCM。微软文档提醒服务需在 logon attempt 前 fully loaded 才能收到 user logon。若 Event 27 初探时 Console session 尚未出现，而用户登录恰好发生在服务尚未进入 RUNNING 的窗口，重试依赖的 `WTS_SESSION_LOGON` 是否送达需要实机/SCM 时序验证。不能仅从“`session-logon` 重试代码存在”推断无竞态。
3. **系统发起自动提交后的 speed-bump/policy 行为。** `GetCredentialCount` 文档明确 Windows 可能把不认为合适的自动登录转成 Sign in 按钮（尤其空密码/锁定等场景）。产品可以请求 auto-logon，但最终由 Windows UI/策略决定；须测普通用户密码、空密码策略和目标 OS policy。
4. **状态覆盖与慢启动硬件。** 20 秒认证总预算从 `Broker::Authenticate` 收到 BeginAuthentication 后开始；Resident warm-up 不阻塞入口但未 ready 会使认证转为按次 Worker 启动。CPU 慢、相机首帧慢、隐私设置/驱动初始化会在这段里竞争预算，需从新日志判断具体阶段。
5. **用户明确切出 tile 的路径。** 用户取消选择会取消当前自动任务并禁止同 generation 自动重试；此设计避免切到密码磁贴后旧结果提交，但 Windows 不同版本如何安排 provider 重新选择仍需确保密码登录入口始终可用。

## 10. 实机验证矩阵

| 测试动作 | 预期入口分类 | 关键日志/检查 |
|---|---|---|
| 首次安装后第一次开机 | 只 seed baseline，不自动启动 | `seeded=true`，无 active generation |
| Start > Shut down，Fast Startup 开启 | 按当前产品策略创建自动入口 | `bootType=1`、新 record、active generation、claim allowed；注意这是混合启动 |
| Start > Restart | 完整启动后创建自动入口 | 新 record、映射 full 类型；进入 Provider 与识别链 |
| 完整关机后通电 | 创建自动入口 | 与 Restart 同类，但用硬件实际冷启动记录验证 |
| Hibernate 后恢复 | 不创建 cold-start 入口 | BootType 不被映射为创建型；PowerResume 可记录但 generation 不变 |
| 同次启动重启 Broker service | 不创建第二个 generation | 相同 EventRecordID，`observed=false` |
| `coldBootAuto=false` 再启动 | 记录 boot evidence，不 claim | `coldBootAuto=false`，不应有自动 `provider.started` |
| 活动 Console session 晚于服务启动 | pending 后由 WTS logon 补查 | `pending=true` 后 `reason=session-logon` 成功建立 generation |
| 界面立即 auto `GetSerialization` 且无 SetSelected | UI 展示识别状态、Ready 后提交一次 | 先 claim 后进入自动任务；仍要求 selected/advised 后启动，真实回调顺序待复测 |
| 慢机首帧超过预算/Worker 崩溃 | 提示失败、不会提交凭据 | `auth.workerFailed` stage/framesReceived/elapsed、`auth.terminal`；可用密码入口 |
| 识别成功但密码已变更/策略拒绝 | Windows 拒绝并报告最终 NTSTATUS | `provider.report=rejected` + `auth.submissionReported status/substatus`，不盲目重试 |

## 微软资料

- [Credential Providers in Windows](https://learn.microsoft.com/en-us/windows/win32/secauthn/credential-providers-in-windows)
- [ICredentialProvider::GetCredentialCount](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovider-getcredentialcount)
- [ICredentialProviderCredential::SetSelected](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovidercredential-setselected)
- [ICredentialProviderCredential::GetSerialization](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovidercredential-getserialization)
- [CREDENTIAL_PROVIDER_USAGE_SCENARIO](https://learn.microsoft.com/en-us/windows/desktop/api/credentialprovider/ne-credentialprovider-credential_provider_usage_scenario)
- [ICredentialProviderEvents::CredentialsChanged](https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialproviderevents-credentialschanged)
- [LPHANDLER_FUNCTION_EX / SERVICE_CONTROL_SESSIONCHANGE](https://learn.microsoft.com/en-us/windows/win32/api/winsvc/nc-winsvc-lphandler_function_ex)
- [Windows System power states / Fast Startup](https://learn.microsoft.com/en-us/windows/win32/power/system-power-states)
- [Fast startup and hybrid shutdown](https://learn.microsoft.com/en-us/troubleshoot/windows-client/setup-upgrade-and-drivers/fast-startup-causes-system-hibernation-shutdown-fail)
- [CredPackAuthenticationBufferW](https://learn.microsoft.com/en-us/windows/win32/api/wincred/nf-wincred-credpackauthenticationbufferw)
