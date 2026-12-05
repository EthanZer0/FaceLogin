# FaceLogin 3.0 后台进程链路图谱与审查

本文按当前工作区代码（`src/broker`、`src/vision`、`src/provider`、`src/console`、`src/core`）整理。目标是回答两个问题：

1. Broker、Provider、Vision、Capture、Console、Deploy 之间到底如何连接，正常/失败/超时分别走哪条链路；
2. 当前链路里有哪些值得修的问题。

> 约定：实线表示控制/调用，虚线表示数据/句柄；绿色为成功，红色为终端失败，橙色为可恢复的进度或降级。本文只新增了说明文档，没有修改运行代码。

## 1. 进程、身份与生命周期

| 进程/模块 | 运行身份 | 生命周期 | 主要接口 | 持有的数据 |
|---|---|---|---|---|
| `LogonUI` 内的 `FaceLoginCredentialProvider.dll` | LogonUI 的 SYSTEM 安全桌面进程内 | 每次登录/锁屏界面 | `FaceLogin3.Auth`、Windows 凭据 UI | 一次认证的 DPAPI 凭据；不读数据库、不加载模型 |
| `FaceLoginBroker.exe` | `LocalSystem`，服务 `FaceLoginBroker3` | 开机到关机 | Auth/Management/Worker 管道，SCM，WTS 事件 | SQLite、DPAPI 密钥使用、日志、模型清单、人脸模板 |
| `FaceLoginVision.exe` | 受限令牌：SYSTEM 去权限 + `Users`/`Everyone` + 每 Worker 随机 SID；单进程 kill-on-close Job | 低内存模式：每次认证；常驻模式：模型常驻 | Worker 私有管道；只读映射 | ONNX 模型、当前帧、embedding；不读数据库/凭据 |
| `FaceLoginCapture.exe` | SYSTEM 去权限（保留 SYSTEM 身份，去掉 privilege）；单进程 Job | 每次认证/预览；不常驻 | Capture 私有管道；可写映射 | 摄像头句柄、原始 BGR 帧；不加载 ONNX、不接收模板 |
| `FaceLoginConsole.exe` + WebView2 | 当前交互用户；设置操作可 `runas` 管理员 | 用户打开期间 | `FaceLogin3.Management` | UI 状态、预览图；不直接读数据库 |
| `FaceLoginDeploy.exe` | 提权管理员 | 安装/部署/修复时 | SCM、注册表、服务健康检查 | 安装/回滚状态；不参与日常认证 |
| Windows `Winlogon`/`LSA`/`SCM` | 系统 | 系统 | 安全桌面、凭据提交、服务控制、LSA | 最终登录/解锁结果 |

关键边界：

- **Broker 是唯一数据库写者和唯一凭据释放者**；Provider 不打开 `accounts.sqlite`，Vision 不接收账号模板或密码。
- **Capture 只负责设备**；Vision 只接收只读像素；Broker 通过显式句柄列表把 Capture 的管道和映射交给 Vision，不把数据库/令牌句柄传下去。
- **常驻模式只常驻 Vision 模型进程**；摄像头和 Capture 仍然只在认证时启动。
- **Provider 的 Auth 管道只允许 SYSTEM**；Management 管道允许交互用户/管理员，但设置写入还要求管理员。

## 2. 总体进程拓扑

```mermaid
flowchart TB
    subgraph UI["登录/交互侧"]
        W["Winlogon / LogonUI<br/>SYSTEM 安全桌面"]
        P["FaceLoginCredentialProvider.dll<br/>in LogonUI"]
        C["FaceLoginConsole.exe<br/>WebView2"]
        D["FaceLoginDeploy.exe<br/>elevated admin"]
        W --> P
    end

    subgraph SVC["FaceLoginBroker.exe / LocalSystem"]
        B["Broker service<br/>FaceLoginBroker3"]
        DB[("accounts.sqlite<br/>DPAPI blobs")]
        REG[("HKLM Registry<br/>LoginEntry / boot record")]
        LOG[("broker.jsonl")]
        B <--> DB
        B <--> REG
        B --> LOG
    end

    subgraph INF["推理与设备侧"]
        V["FaceLoginVision.exe<br/>restricted token + Job"]
        CAP["FaceLoginCapture.exe<br/>SYSTEM no privileges + Job"]
        MAP[("unnamed pixel section<br/>1920x1080x3 max")]
        CAM["Camera device"]
    end

    P <-->|"Auth pipe<br/>SYSTEM only<br/>JSON Envelope"| B
    C <-->|"Management pipe<br/>SYSTEM/Admin/IU<br/>JSON Envelope"| B
    D -->|"SCM / registry / health"| B

    B -. "create per auth or resident" .-> V
    B -. "create per auth/preview" .-> CAP
    B -->|"CBOR command / progress"| V
    V -->|"CBOR analysis"| B
    V -->|"frame request"| CAP
    CAP -->|"frame metadata"| V
    CAP -. "writable BGR" .-> MAP
    MAP -. "read-only map" .-> V
    CAP <--> CAM

    P -->|"GetSerialization / CredPack"| W
    W -->|"NTSTATUS: logon/unlock result"| P
    P -->|"SubmissionResult"| B
```

### 2.1 句柄关系（尤其是常驻模式）

```mermaid
flowchart LR
    B["Broker"]
    CAP["Capture<br/>writable mapping"]
    V["Vision<br/>read-only mapping"]

    B -->|"create + own process/job"| CAP
    B -->|"create + own process/job"| V
    B -->|"capture pipe: server end"| CAP
    B -->|"worker pipe: server end"| V
    CAP -->|"frame section handle"| B
    B -->|"DuplicateHandle: capture pipe + frame"| V
    CAP -. "writes BGR" .-> V
    V -. "reads BGR only" .-> CAP
```

低内存模式与常驻模式的差异只在 **Vision 何时创建、何时销毁**：

```mermaid
flowchart TB
    subgraph LOW["resident=false（低内存）"]
        B1["Broker"] --> C1["Capture 每次认证创建"]
        B1 --> V1["Vision 每次认证创建<br/>加载模型"]
        C1 --> V1
        V1 --> C1
    end

    subgraph FULL["resident=true（完整常驻）"]
        B2["Broker"] --> V2["Vision 常驻<br/>只加载模型，不持摄像头"]
        B2 --> C2["Capture 每次认证创建"]
        C2 --> V2
        V2 --> C2
    end
```

## 3. 认证成功主链路

```mermaid
sequenceDiagram
    autonumber
    participant L as LogonUI + Provider
    participant B as Broker (SYSTEM)
    participant C as Capture
    participant V as Vision
    participant S as Store/DPAPI
    participant W as Windows/LSA

    Note over L: 锁屏：默认人脸磁贴<br/>按任意键触发（冷启动可 claim 自动尝试）
    L->>B: BeginAuthentication(attempt, session, scenario)
    B->>B: InspectPeer / Authorize<br/>LockedOwner(session)<br/>cameraMutex 租约
    B->>B: 读取 settings / model manifest / faces

    alt resident=true
        B->>V: EnsureResident（模型已就绪）
        B->>C: 创建本次 Capture
        B->>V: beginSession(capturePipe, captureFrame)
    else resident=false 或常驻会话启动失败
        B->>C: 创建 Capture
        B->>V: 创建 Vision（加载模型）
        Note over V,C: Vision 通过私有管道向 Capture 请求帧
    end

    loop 直到 20 秒预算、用户取消或终态
        V->>C: 请求下一帧(after)
        C-->>V: width/height/frameId/capturedAt
        V->>V: 只读拷贝；旋转；检测；对齐；模糊/尺寸/多脸；活体；识别
        V-->>B: CBOR analysis（status/embedding/live/分数）
        B->>B: 更新状态门控；匹配（锁屏绑定 owner）
        B-->>L: Progress(status)
        L-->>B: Progress ACK
    end

    alt 连续两帧 live + match
        B->>V: endSession（常驻）或停止 Worker
        V-->>B: sessionEnded（常驻）
        B->>S: Account + Password(DPAPI)
        B-->>L: AuthenticationResult(ok=true, identity, encrypted credential)
        L->>L: 解包/UPM/MSA/AD 身份；CredPack
        L->>W: 提交 LSA 登录/解锁
        W-->>L: NTSTATUS
        L->>B: SubmissionResult(accepted=true/false)
        B->>B: Completed；关闭 Auth pipe
    else 活体失败
        V-->>B: liveness.antispoofFailed + embedding
        B->>B: 立即 Stop Worker/Capture
        B-->>L: AttemptFailed(kind=liveness, code=liveness.antispoofFailed)
        L-->>B: AttemptResultAck
        L->>L: 显示“活体检测失败”，等待按键重试
    else 其他终端错误
        B-->>L: AttemptFailed(kind, code)
        L-->>B: AttemptResultAck
        L->>L: 本地化错误/可重试状态
    end
```

### 3.1 为什么成功要等两帧

`Broker::Authenticate` 不是收到一帧 `vision.ready` 就成功：

1. `Pipeline::Analyze` 先做检测、尺寸、模糊、活体、识别；
2. `Broker` 只在 `frame.value("live") == true` 时累计 `consecutive`；
3. 同一候选 SID 连续两帧才进入 `Verifying`，然后停止摄像头并读取账号密码；
4. 这样避免单帧抖动/误检直接提交 Windows 凭据。

`ProgressStatusGate` 只对 `vision.multipleFaces`、`vision.noFace`、`vision.noMatch` 做短暂去抖；**认证终态不经过这个门控**。

## 4. 认证决策树：所有主要成功/失败分支

```mermaid
flowchart TD
    A["BeginAuthentication"] --> B{"Peer / session / 类型授权?"}
    B -->|否| F1["AttemptFailed<br/>ipc.denied / ipc.session / auth.*"]
    B -->|是| C{"cameraMutex 租约?"}
    C -->|否| F2["AttemptFailed<br/>camera.busy"]
    C -->|是| D{"model manifest / liveness 可用?"}
    D -->|否| F3["AttemptFailed<br/>model.* / liveness.modelMissing"]
    D -->|是| E{"resident 会话启动?"}

    E -->|失败| E1["记录 resident.sessionFailed<br/>重置 resident<br/>降级到低内存 Worker"]
    E -->|成功或低内存| L["帧循环，最多 20 秒"]

    L --> P{"帧类别/状态"}
    P -->|"noFace / multipleFaces<br/>tooSmall / blurry / noMatch"| G["Progress + ACK<br/>继续等待"]
    G --> L
    P -->|"liveness.antispoofFailed"| F4["立即 Stop<br/>AttemptFailed<br/>kind=liveness"]
    P -->|"ready + live"| M{"同一 SID 连续 2 帧?"}
    M -->|否| L
    M -->|是| S["停止 Worker/Capture<br/>读取账号/密码<br/>发送 AuthenticationResult"]

    L -->|"ipc.timeout 且已到总预算"| F5["AttemptFailed<br/>vision.timeout / kind=timeout"]
    L -->|"其他 ipc.*"| F6["AttemptFailed<br/>kind=transport"]
    L -->|"camera.*"| F7["AttemptFailed<br/>kind=camera"]
    L -->|"model.*"| F8["AttemptFailed<br/>kind=model"]
    L -->|"sessionEpoch 变化"| F9["AttemptFailed<br/>auth.sessionChanged / kind=auth"]
    L -->|"用户取消 / ACK=Cancel"| F10["AttemptFailed<br/>auth.cancelled / kind=auth"]

    S --> T{"账号/密码可读取?"}
    T -->|否| F11["AttemptFailed<br/>account.* / store.*（当前映射为 internal）"]
    T -->|是| U["发送 AuthenticationResult(ok=true)"]
    U --> V{"Provider 能完成 GetSerialization?"}
    V -->|本地失败| P1["Provider 本地 Failed<br/>Broker 记 auth.submissionUnreported"]
    V -->|成功| W["LSA 登录/解锁"]
    W --> X{"NTSTATUS >= 0?"}
    X -->|是| Y["SubmissionResult(accepted=true)<br/>Broker Completed"]
    X -->|否| Z["SubmissionResult(accepted=false)<br/>Provider 显示 credential.rejected"]
```

### 4.1 Broker 侧终态传递

```mermaid
sequenceDiagram
    participant B as Broker
    participant P as Provider

    B->>P: AttemptFailed{ok:false, kind, code}
    P->>P: 记录 status；AttemptRunner 标记 terminal
    P-->>B: AttemptResultAck{same request/attempt/session}
    B->>B: 记录 auth.terminal<br/>acknowledged=true
    Note over B,P: 只有 ACK 后才主动断开 Auth pipe
    B--xP: DisconnectNamedPipe

    alt ACK 丢失/Provider 已断开
        B->>B: auth.terminalAckFailed<br/>仍以失败帧为准，不当作成功
        B->>B: DisconnectNamedPipe
    end
```

注意：`AttemptFailed` 的文本不是可信 UI 文本。Broker 只发送 `kind + code`，Provider 通过 `StatusKey`/`Locale` 做白名单本地化；未知键统一变成 `provider.error`，不会把内部异常原文直接显示在锁屏。

## 5. 常驻 Vision 生命周期

```mermaid
stateDiagram-v2
    [*] --> Absent
    Absent --> Starting: resident=true<br/>service start / settings save / auth ensure
    Starting --> Idle: residentReady<br/>模型加载完成
    Starting --> Failed: model/hash/worker 启动失败
    Failed --> Absent: ResetResident
    Idle --> Session: BeginAuthentication<br/>创建 Capture + beginSession
    Session --> Idle: endSession + sessionEnded
    Session --> Ending: 认证终态/取消/错误
    Ending --> Idle: sessionEnded
    Ending --> Absent: sessionEnd 失败/进程退出
    Idle --> Absent: resident=false / stop
    Session --> Absent: stop
```

常驻进程的空闲循环：

```text
residentReady
  -> ReadEnvelope(30s)
       timeout -> 继续等待（不退出）
       stop -> 退出
       beginSession -> 进入会话
  -> 会话内：请求 Capture 帧 -> Analyze -> Send
  -> ReadEnvelope(30s)
       stop -> 退出
       endSession -> sessionEnded -> 回到空闲
```

> 之前发现的“30 秒空闲后常驻 Vision 退出”就是外层 `ReadEnvelope` 超时被当成错误；当前已改为超时重试。该修复已由空闲 40 秒实测验证。

## 6. 预览、录入与管理链路

```mermaid
sequenceDiagram
    autonumber
    participant C as Console/WebView2
    participant B as Broker
    participant P as Preview 线程
    participant CAP as Capture
    participant V as Vision

    C->>B: StartPreview
    B->>B: ResolveToken；cameraMutex
    B->>P: 启动 Preview 线程
    B-->>C: {token}
    P->>CAP: 创建 Capture（continuous）
    P->>V: 创建 Vision（asyncPreview）
    loop Console 轮询
        C->>B: EnrollmentStatus(token)
        B-->>C: latest state/status/preview
        V-->>P: preview/analysis 帧
        P->>P: 抽帧、叠加 tracking、限制交付频率
    end
    C->>B: CaptureEnrollment(token)
    B->>P: 设置 captureEpoch
    P->>P: 只接受 captureEpoch 之后的新帧
    P->>P: 连续 2 个合格样本 -> pending nonce
    B-->>C: state=ready + nonce
    C->>B: CommitEnrollment(nonce, credential)
    B->>B: ValidatePassword(LSA)
    B->>B: Store::Enroll 事务
    B-->>C: saved=true
```

管理/设置链路：

```mermaid
flowchart LR
    C["Console WebView2"] -->|"Management pipe"| B["Broker"]
    B --> M{"Manage(type)"}
    M -->|"Health / ListFaces"| R1["只读设置/账号列表"]
    M -->|"Settings 空 body"| R2["读取 settings"]
    M -->|"Settings 非空"| A{"caller admin?"}
    A -->|否| E1["ipc.adminRequired"]
    A -->|是| R3["Store::Settings 校验并写入"]
    M -->|"ActivateModel"| A
    R3 --> RR["RefreshResident（响应后）"]
    M -->|"BeginEnrollment / StartPreview"| CAM["临时 Capture + Vision"]
    M -->|"Diagnostics"| D["模型检查、可选 camera probe、日志尾部"]
    C -->|"runas"| DEP["FaceLoginDeploy.exe"]
    DEP --> SCM["SCM / 注册表 / health / rollback"]
```

### 6.1 录入失败分支

| 阶段 | 失败 | 结果 |
|---|---|---|
| StartPreview | `camera.busy` | 管理响应失败；不启动新预览 |
| Preview | `camera.*` / `model.*` / `liveness.*` | `state=failed`，Console 显示本地化状态 |
| CaptureEnrollment | `enrollment.expired` / 无新帧 | 不产生 nonce |
| 连拍 | 不满足 2 个合格样本 | 继续或超时，不提交 |
| Commit | `enrollment.expired` / `credential.validation` / `identity.mismatch` | 事务不提交 |
| Commit | `store.*` / `enrollment.limit` | 事务回滚/拒绝 |

### 6.2 部署、启用与回滚链路

```mermaid
sequenceDiagram
    autonumber
    participant C as Console
    participant D as FaceLoginDeploy（提权）
    participant SCM as SCM
    participant B as Broker
    participant P as Provider DLL

    C->>D: runas deploy / recover
    D->>D: Admin 检查 + DeploymentLock
    D->>SCM: prepare（停止旧服务/旧 Provider）
    D->>SCM: start 新 Broker 服务
    D->>B: Health（模型/服务）
    alt health 失败
        D-->>C: deployment.modelRequired / serviceFailed / healthFailed
        D->>D: 按需恢复旧 Provider/服务
    else health 通过
        D->>D: backup legacy registration/service state
        D->>P: LoadLibrary + DllRegisterServer
        alt 注册失败
            D->>D: undo provider + restore legacy
            D-->>C: deployment.failed / rollbackFailed
        else 成功
            D-->>C: deployed
        end
    end
```

部署失败码来自 `include/fl/deployment.hpp`：`20 modelRequired`、`21 serviceFailed`、`22 installRequired`、`23 healthFailed`、`24 busy`、`25 rollbackFailed`。部署链不属于日常认证，但会决定 Provider 是否被注册、Broker 是否自启，故单独列出。

## 7. 冷启动/登录入口链路

```mermaid
sequenceDiagram
    autonumber
    participant SVC as Broker service
    participant EV as Kernel-Boot Event 27
    participant REG as LoginEntry registry
    participant P as Provider
    participant B as Broker auth pipe

    SVC->>EV: QueryLatestKernelBootEvidence()
    EV-->>SVC: recordId + BootType
    alt FullStartup / FastStartup 且 coldBootAuto=true
        SVC->>REG: Begin(session, bootRecord)
        REG-->>SVC: generation
    else HibernateResume / 非冷启动 / 已 seed
        SVC->>SVC: 不创建新 generation
    end

    P->>REG: GetGeneration/IsPending
    P->>B: ClaimAutomaticAttempt(generation, session)
    B->>B: 校验 coldBootAuto + peer.session
    B->>REG: TryClaim(generation, session)
    REG-->>B: allowed true/false
    B-->>P: allowed
    alt allowed
        P->>P: automatic=true
        P->>B: BeginAuthentication
    else denied / 非冷启动
        P->>P: 只显示默认磁贴，等待按键
    end

    SVC->>REG: WTS_SESSION_DESKTOP_READY / UNLOCK -> Complete
    SVC->>REG: WTS_SESSION_LOGOFF -> Begin（coldBootAuto）
```

冷启动链路的失败/降级：

- Event Log 查询失败：记录 `loginEntry.bootEvidence ok=false`，不自动创建入口；
- 控制台会话尚不可用：记录 `pending`，等 `WTS_SESSION_LOGON` 重试；
- 第一次看到 boot record：只 seed `LastKernelBootRecord`，不在首次安装时误触发；
- `BootType` 为 hibernate-resume：不当作冷启动；
- `coldBootAuto=false`：不创建入口；
- Provider `TryClaim` 失败/已被 claim：不启动自动尝试，仍显示默认人脸磁贴等待按键；
- `WTS_SESSION_DESKTOP_READY`/`UNLOCK`：完成入口，后续不再自动 claim。

相关事件：

- `service-start` / `power-resume`：读取最近一次 Kernel-Boot Event 27；
- `WTS_SESSION_LOGON`：会话号可用后重试 boot evidence；
- `WTS_SESSION_LOGOFF`：需要时创建下一次登录入口；
- `WTS_SESSION_DESKTOP_READY` / `WTS_SESSION_UNLOCK`：完成入口；
- 锁屏/断开：递增 `sessionEpoch`，取消 enrollment；认证循环检测到 epoch 变化后失败。

## 8. 失败分类与 UI 呈现总表

| 触发点 | code 示例 | `FailureKind` | Broker 是否发终态 | Provider/UI |
|---|---|---|---|---|
| Provider 连不上服务 | `service.unavailable` | 无（Provider 本地） | 否 | 服务不可用 |
| 非 SYSTEM/未授权 | `ipc.denied` / `ipc.session` | auth/internal | 是（若已收到请求） | 访问拒绝/重试 |
| 摄像头租约冲突 | `camera.busy` | camera | 是 | 摄像头忙碌 |
| 摄像头驱动/超时 | `camera.timeout` / `camera.failure` | camera | 是 | 摄像头错误 |
| 模型缺失/哈希/兼容性 | `model.*` | model | 是 | 模型错误 |
| 活体模型缺失 | `liveness.modelMissing` | liveness | 是 | 活体不可用 |
| 活体拒绝 | `liveness.antispoofFailed` | liveness | 是，立即停止 | 活体检测失败，按键重试 |
| 无人脸/多脸/太小/模糊/不匹配 | `vision.noFace` / `vision.multipleFaces` / `vision.tooSmall` / `vision.blurry` / `vision.noMatch` | 无（progress） | 否，直到超时 | 引导文案 |
| 真实识别预算耗尽 | `vision.timeout` | timeout | 是 | 识别超时 |
| Worker 管道在预算前断开 | `ipc.transfer` / `ipc.disconnected` / `ipc.result` | transport | 是 | 通信中断 |
| Worker `ipc.timeout` 且预算已到 | `ipc.timeout` → broker 改 `vision.timeout` | timeout | 是 | 识别超时 |
| 会话变化 | `auth.sessionChanged` | auth | 是 | 会话已变化 |
| 用户取消/ACK=Cancel | `auth.cancelled` | auth | 是（尽力） | 已取消 |
| 账号身份/密码读取 | `identity.*` / `credential.*` | account | 是 | 账号/凭据错误 |
| 数据损坏 | `account.missing` / `store.*` | **当前为 internal** | 是 | 当前落到通用错误 |
| Windows 拒绝 | `SubmissionResult(accepted=false)` | 无新终态 | 否（成功结果已发） | `credential.rejected` |
| 终态 ACK 丢失 | `auth.terminalAckFailed` | 无 | 已写失败帧 | 以失败帧为准；记录日志 |

### 8.1 为什么“断管”和“识别超时”必须分开

`Broker::Authenticate` 对 `worker.Next` 的异常做了专门区分：

```text
ipc.timeout 且 GetTickCount64() >= end   -> vision.timeout（真正的预算耗尽）
ipc.timeout 但还没到 end                 -> ipc.timeout（transport）
ipc.transfer / disconnected / result     -> ipc.*（transport）
camera.*                                 -> camera.*
model.*                                  -> model.*
```

这样 Provider 不会再把一次管道断开误显示成“识别超时”，也不会把真实的人脸识别超时伪装成通信错误。

## 9. 审查发现

以下按影响排序。`P1` 是应尽快处理的正确性/可用性问题，`P2` 是中等风险或会导致难诊断的问题，`P3` 是优化/可观测性问题。

### P1-1 常驻会话收尾超时可能造成 resident 协议错位

**证据**

- `src/broker/worker.cpp:270-304`：`EndSession()` 先写 `endSession`，随后把 `session_ = false`，再最多等 3 秒的 `sessionEnded`；
- `src/broker/broker.cpp:126-141`：`AuthWorkers::Stop()` 捕获 `EndSession` 异常，只记录 `auth.sessionStopFailed`，不重置 resident；
- `src/vision/resident.cpp:53-75`：会话内循环只处理 `stop` / `endSession`，收到意外的 `beginSession` 不会建立新会话。

**场景**

Vision 正在分析一帧且耗时超过 3 秒（antelopev2/慢 CPU/系统繁忙）时：

1. Broker 发送 `endSession`，等待 3 秒超时；
2. `session_` 已被置为 false；
3. Vision 仍在旧会话里完成推理；Broker 的下一次认证可能已经发送 `beginSession`；
4. Vision 把 `beginSession` 当作旧会话的“下一条命令”忽略，继续等旧 Capture 帧；
5. 下一次认证表现为通信/超时失败，直到 resident 被重置或进程退出。

**建议**

- `EndSession` 的任何失败都应让 resident 进入“不可复用”状态；由 Broker 在下一次认证前 `ResetResidentLocked()`，或直接终止该 resident 进程；
- 或者让 resident 在会话内收到 `beginSession` 时显式报 `vision.sessionProtocol` 并退出；
- 增加一个“Vision 分析阻塞 >3 秒”的故障注入测试，验证下一次认证能自动恢复。

### P1-2 常驻首次认证可能在 Provider 读超时之后才开始

**证据**

- `src/broker/broker.cpp:821-884`：`EnsureResidentLocked()`（内部 `WaitReady` 最长约 23 秒）和 `workers` 创建都在 `end = now + 20s` **之前**；
- `include/fl/auth_budget.hpp:17`：Provider 单次 `ReadEnvelope` 超时为 25 秒；
- `src/broker/broker.cpp:1016`：Broker 还要等 Provider 的 Progress ACK，最长 10 秒。

**场景**

用户刚打开 `resident=true`，或 resident 进程刚被回收：

1. Provider 已发出 `BeginAuthentication` 并开始读第一帧；
2. Broker 在 `EnsureResidentLocked` 里加载模型/等待 `residentReady`；
3. 模型加载 + Capture 创建超过 Provider 的 25 秒首读超时；
4. Provider 先断开；Broker 之后才写 Progress/AttemptFailed，terminal ACK 失败；
5. 用户看到的是通信/超时类错误，不是“正在准备”或具体模型状态。

**建议**

- 把认证预算起点提前到收到 `BeginAuthentication` 时；
- 在任何模型/Worker 初始化之前先发一条 `provider.preparing`，并让 Provider 的总等待预算覆盖初始化；
- 或者把 resident 预热放到设置保存/服务启动的后台任务，认证路径只等待一个**有上限**的 ready 状态；超时则直接走低内存 fallback，而不是拖住首个请求。

### P1-3 `LockedOwner` 的空值回退是 fail-open

**证据**

- `src/broker/broker.cpp:84-101`：`WTSQueryUserToken` 失败且 `WTSUserName` 为空时返回空字符串；
- `src/broker/broker.cpp:821`：认证直接使用该值；
- `src/core/matching.cpp:59-60`：`target` 为空时允许匹配任意 SID。

**影响**

如果锁屏会话中 `WTSQueryUserToken` 失败、同时 `WTSUserName` 取不到，`owner` 为空。此时 `MatchFace` 的 `target` 约束被跳过：任意已录入用户的人脸都可能被选中，Broker 随后释放该账号的 DPAPI 凭据。Windows LSA 可能最终拒绝错误账号，但**授权判断不应该依赖 LSA 兜底**。

**建议**

- 把 `scenario` 传入 `Authenticate`；
- 对 `CPUS_UNLOCK_WORKSTATION`：`LockedOwner` 为空必须 `auth.sessionOwner` 失败并终止；
- 只在 `CPUS_LOGON` 才允许“搜索所有已录入账号”的空 target；
- 为这个 fail-closed 分支加测试。

### P2-1 Progress ACK 没有按总预算裁剪

**证据**

- `include/fl/auth_budget.hpp:8-17`：总预算 20 秒，Progress ACK 10 秒，Terminal ACK 2 秒，Provider 读 25 秒；
- `src/broker/broker.cpp:1016`：ACK 等待没有使用 `end - now`，总是 10 秒。

**影响**

在预算末尾收到一帧时，Broker 可能等到 30 秒左右才发终态；Provider 的读超时/ACK 时序可能先结束，产生“通信中断”而不是真实结果。当前大多数 ACK 很快，所以不是每次复现，但属于预算语义不闭合。

**建议**

- ACK 等待使用 `min(ProgressAckMs, end - now)`，并保证至少留出 terminal ACK 的时间；
- 或将 Provider 读预算改为覆盖 `TotalMs + ProgressAckMs + TerminalAckMs + WorkerGraceMs`，并写测试验证最坏时序。

### P2-2 Management 管道是单实例，低权限用户可造成 30 秒阻塞

**证据**

- `src/core/transport.cpp:159-162`：Management 管道 `nMaxInstances=1`；
- `src/core/transport.cpp:155`：ACL 允许 `IU`（交互用户）读写；
- `src/broker/broker.cpp:1044` 左右：服务端用默认 30 秒 `ReadEnvelope` 等请求。

**影响**

任意本地交互用户都可以连接 Management 管道后不发送完整请求，让 `Serve(false)` 阻塞最多 30 秒；控制台的健康检查、设置、预览状态会排队。它不能直接读数据库或认证，但属于低权限 DoS/体验问题。

**建议**

- 管理管道允许多个实例，或首帧使用更短的超时；
- 对单用户/单会话限制并发；
- 将长耗时操作（预览、诊断）与轻量健康检查分流。

### P2-3 `Health.resident` 是配置值，不是进程真实状态

**证据**

- `src/broker/broker.cpp:595`：`{"resident", settings.value("resident", false)}`；
- `resident_` / `resident_->Alive()` 没有被 `Health` 返回。

**影响**

resident 进程崩溃/被结束后，`health` 仍显示 `resident=true`；Console/Deploy 可能误判“完整常驻已生效”，直到下一次认证才尝试重启。

**建议**

增加 `residentProcessAlive`、`residentReady`、`residentPid`（可选）等字段；`resident` 保留“配置值”，两者分开。

### P2-4 一条损坏的人脸模板会让所有认证失败

**证据**

- `src/core/storage.cpp:218-243`：`Store::Faces()` 遍历所有行，任一 DPAPI 解密失败、embedding 尺寸错误或 `Normalize` 失败都会抛异常；
- `src/broker/broker.cpp:846-850`：认证前一次性加载全部模板。

**影响**

单个损坏行/旧格式 embedding 会让所有用户都无法认证；错误被归为 `store.*`，UI 只看到通用错误。

**建议**

- 按行捕获损坏，记录 `store.faceSkipped`（只记录 id/sid 哈希，不记录 embedding），继续加载其他账号；
- 至少保留“损坏账号自身失败、其他账号仍可认证”的降级策略；
- 或在录入/迁移时做完整性校验并在启动诊断中报告。

### P2-5 `Settings` 读取也会触发 `RefreshResident`

**证据**

- `src/broker/broker.cpp:1080-1081`：只要 `request.type == Message::Settings` 就调用 `RefreshResident()`，不区分空 body 的读取和实际保存。

**影响**

读取设置可能启动/重启模型进程，阻塞 Management 管道；如果 resident 为 true 但进程已死，一次普通读取会隐式拉起模型。行为上不致命，但不符合“读操作”的预期，也让诊断更难。

**建议**

只在 `body` 非空且实际保存成功后刷新；读取路径只返回配置。

### P2-6 常驻配置包含摄像头字段，改摄像头会无谓重启模型

**证据**

- `src/broker/broker.cpp:254-258`：`residentConfig_` 是完整配置，比较时包含 `camera`；
- 常驻 Vision 并不持有摄像头，摄像头只在 Capture 中使用。

**影响**

用户切换摄像头设备时，常驻模型进程被重启；这会造成一次不必要的模型加载和认证延迟。

**建议**

为 resident 只保留模型相关字段（`model`、`liveness`、阈值、`rotation` 等），把 `camera`、预览相关字段排除在 resident 配置比较之外。

### P2-7 账号/存储错误被归为 `internal`

**证据**

- `include/fl/auth_failure.hpp`：只把 `identity.*`、`credential.*` 映射为 `account`；
- `src/core/storage.cpp:202-205` 抛 `account.missing`，`src/core/storage.cpp:207-210` 抛 `store.corrupt`；
- `StatusKey` 也没有 `account.*` 白名单。

**影响**

`account.missing` / `store.*` 的 `kind` 是 `internal`，UI 最终显示通用 `provider.error`。这不会泄漏内部细节，但会让“账号数据损坏/缺失”和真正的内部 bug 混在一起，降低可诊断性。

**建议**

把 `account.*` 映射为 `account`；`store.*` 可映射为 `internal` 但单独记录；UI 仍使用通用文案，不直接暴露数据库细节。

### P2-8 `responseSent` 没有覆盖认证成功路径

**证据**

- `src/broker/broker.cpp:1043`：`responseSent` 初始 false；
- Management 分支在写响应后设为 true（约 1078-1079）；
- `Authenticate()` 写 `AuthenticationResult` 后没有回传 `responseSent`。

**影响**

正常情况下 `Authenticate` 写完成功结果就返回，不会进入 catch。但如果写结果过程中出现异常（尤其是部分写入后断管），`Serve` 可能尝试在同一个管道上再发 `AttemptFailed`，形成“先成功帧、后失败帧”的混乱。概率低，但协议上应避免。

**建议**

让 `Authenticate` 返回“已写终态”标志，或在 `Serve` 中把成功结果写入视为已响应；一旦发出 `AuthenticationResult`，不再发 `AttemptFailed`，只记录断管。

### P3-1 `Diagnostics` 对普通交互用户开放日志尾部/摄像头探测

**证据**

- `src/core/transport.cpp:147`：只有 `Settings` / `ActivateModel` 要求管理员；
- `src/broker/broker.cpp:585-650`：`Diagnostics` 返回最近日志事件，并可选启动 camera probe。

**影响**

普通交互用户可以读取 Broker 日志尾部（含事件、状态、分数、会话号）并触发摄像头探测。当前日志未包含明文密码/模板，但这是不必要的信息暴露面，也可能触发隐私指示灯。

**建议**

`Diagnostics` 的 `validateCapture` 和日志尾部要求管理员，或做字段级脱敏；普通健康检查只返回模型/服务状态。

### P3-2 `WTS_SESSION_LOGOFF` 不限制当前控制台会话

**证据**

- `src/broker/broker.cpp:34-50`：任意 session 的 logoff 都可能 `login_entry::Begin(session, 0)`。

**影响**

后台/远程会话注销可能创建与当前控制台无关的 login-entry generation；由于 `IsPending` 绑定 session，通常不会误触发，但会留下陈旧状态，增加诊断复杂度。

**建议**

只对 `WTSGetActiveConsoleSessionId()` 或当前 LogonUI 会话创建入口；其他 session 仅递增 epoch/取消 enrollment。

### P3-3 冷启动入口的完成/claim 竞态仍需实机验证

**证据**

- `src/broker/broker.cpp` 的 `SessionChanged` 在 `WTS_SESSION_DESKTOP_READY` 直接 `login_entry::Complete`；
- Provider 在 `RefreshLoginEntry`/`SetSelected` 才 `TryClaim`。

**影响**

如果 Provider 枚举/claim 晚于 Desktop Ready，入口会被标记完成，冷启动自动尝试可能被跳过。正常 LogonUI 时序下通常 claim 在前，但目前没有真实重启验收数据，不能宣称已覆盖。

**建议**

在真实冷启动 + 快速登录/慢 LogonUI 两种时序下测试；必要时让 `Complete` 延迟到首次 Provider claim 或明确的登录结果。

## 10. 当前验证状态

本轮实际执行：

- 前端测试：`11` 个测试文件、`57/57` 通过；
- 原生测试：Windows 构建目录 `106/106` 通过；
- 代码审查：覆盖 Broker、Worker、resident、Capture、Vision pipeline、Provider、auth terminal、management/auth pipe、storage/matching；
- 未进行真实锁屏、真实摄像头、真实 Windows 登录、DPI/多显示器验收。

已经验证过、但不应被本文夸大的历史结果：

- 常驻 Vision 空闲超过 40 秒仍存活；
- 当前安装的常驻模式只保持 Vision，不保持 Capture/摄像头。

## 11. 推荐的修复顺序

1. **P1-3**：锁屏 owner 为空时 fail-closed；
2. **P1-1**：resident `EndSession` 失败后强制 reset/终止，避免协议错位；
3. **P1-2**：认证预算从 `BeginAuthentication` 开始，先发 `provider.preparing`，限制 resident 预热等待；
4. **P2-1**：ACK 等待按剩余预算裁剪，补最坏时序测试；
5. **P2-3 / P2-4**：健康状态暴露真实 resident 状态；损坏模板按行隔离；
6. **P2-2 / P2-8 / P3-1**：管理管道并发/首帧超时、认证成功后的响应标志、Diagnostics 权限收敛。

最后再补真实锁屏与断电/重启验收；在这些测试完成前，报告应区分“代码路径已验证”和“真实 Windows 登录已验收”。
