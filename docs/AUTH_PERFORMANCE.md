# 冷启动人脸认证计时

基于回退版 `2d89095`。保留磁贴激活、一次性资格、认证与凭据提交顺序。Broker 在每个已经进入认证的尝试结束后写一条 `auth.performance`，详细数据位于安装目录的 `data/private/logs/broker.jsonl`，也可从管理员详细诊断获取。登录磁贴回调只读时钟，计时字段随现有消息传输。

| 字段 | 读取方式 |
| --- | --- |
| `startedTick`、`request`、`attempt`、`session`、`providerPid` | 关联同次启动内的记录。尝试号可能在 Provider 进程重建后重新编号。 |
| `providerStart` | 触发方式、进入选中逻辑的 tick、任务启动与连接耗时。选中 tick 也可能来自当前兼容分支对 `SetSelected` 的内部调用。与同一次启动的 `loginEntry.bootEvidence.time` 对比，可估算入口建立到磁贴激活的等待。 |
| `workerMode` | `resident` 为复用，`cold` 为按次加载，`coldNoResident` 为已启用常驻但尝试没有找到可复用实例，`coldAfterResidentFailure` 为常驻会话启动失败后按次加载。 |
| `broker` | 会话绑定、初始化、模型校验、档案读取、Worker 启动、从开始到收到首帧分析、从开始到确认匹配、结束采集、交付凭据、等待 Windows 结果。按次启动的 `workerModelInitMs` 包含 Vision 一侧的模型校验和 ONNX 会话初始化。 |
| `capture` | 设备打开耗时、第一次读帧耗时、从开始打开设备到读到第一帧的耗时、Vision 请求并复制首帧的耗时。打开到第一帧包含 Capture 等待 Vision 请求的时间。 |
| `firstAnalysis`、`firstIdentityAnalysis`、`visionAnalyzeTotalMs` | 第一张分析帧及首次产生特征的帧各自的内部时间，以及本次收到的所有分析帧耗时总和。只保留分段时长。 |
| `providerSubmission` | 任务到 `Ready`、通知和序列化、序列化到 Windows 回报的时间。通知时间是安排回调的时刻。仅在收到 `ReportResult` 回传时可取得此组计时。 |
| `outcome`、`lastStage` | 完成、拒绝、未收到提交结果或中途结束，以及最后到达的阶段。未完成的阶段可能没有耗时字段，具体失败原因见同尝试的 `request.failed` 和 `auth.terminal`。 |

同一条记录中的部分区间会重叠，例如相机打开与模型加载、首帧读取与 Vision 的取帧等待。累计值 `firstAnalysisFromBeginMs`、`matchFromBeginMs`、`handoffFromBeginMs` 是从 Broker 开始认证算起的里程碑，不能相加。另可用 `resident.started` 中的 `modelVerifyMs` 和 `launchToReadyMs` 判断后台预热何时完成。

性能采样按完整启动、快速启动和普通锁屏分别记录，记录模型、活体模式与常驻设置。以 `workerMode` 分组比较，优先看 `taskToReadyMs`、模型准备和首帧。单次成功样本可以定位时间落点，P95 需要多次样本。

## 常驻模型复用

Broker 在已受保护的本机 NTFS 模型目录内，保存通过 SHA-256 校验并完成加载的常驻模型清单。保存前后对照文件身份，包括清单和每个权重文件。认证复用常驻模型时，先核对当前配置、模型路径、卷标识、文件 ID、大小、写入和变更时间，交付凭据前再核对一次。快照只保存在当前 Broker 进程内。文件发生变化或无法验证时走完整校验，已经开始的认证发现模型变动时结束该次尝试。

同一模型仍在预热时，Broker 可在本次认证预算内最多等待 1,200 ms。实例仍不可用时回到完整校验，并在启动按次 Worker 前再次查找已就绪的常驻实例。常驻会话启动失败时，按次 Worker 使用重新验证的模型。模型加载和等待都发生在 Broker 与 Vision，磁贴触发条件沿用回退版。

在 `auth.performance.broker` 中查看 `residentWaitMs`、`modelIdentityCheckMs`、`modelIdentityRecheckMs` 和 `modelVerification`。当 `modelVerification=residentVerified` 时，完整 SHA-256 计时 `modelVerifyMs` 缺省。完整校验或常驻失败后回退则记录 `full` 或 `fullAfterResidentFailure`。完整启动可能把一部分原先的校验时间换成等待常驻模型，比较新旧版本时同时看 `taskToReadyMs` 与 `workerMode`。

## 摄像头打开分段

`auth.performance.capture.backend` 记录最终使用 Media Foundation 或 DirectShow。以首个有效帧为载体回传数据，因此在打开失败或始终无有效帧时，仍使用原有错误日志。

- `cameraStartupMs` 是 Capture 内部的 COM 与 Media Foundation 初始化，在 `Camera::Open` 之外。
- `mfEnumerateMs` 和 `mfSelectMs` 分别是枚举设备和选定设备。随后是 `mfActivateMs` 的源激活、`mfReaderMs` 的读取器创建及 `mfFormatMs` 的媒体类型协商与结果读取。
- `mfAttemptMs` 包含整个 Media Foundation 尝试，包括已记录的子阶段。回退到 DirectShow 时另外记录 `mfCleanupMs` 及 `directShowOpenMs`，未进入的阶段省略。
- `firstReadMs` 仍从 Capture 开始读取首帧计时。不要把 `cameraOpenMs`、Media Foundation 子阶段及 Vision 取帧等待直接相加，它们包含重叠区间。

## 相机打开与常驻预热重叠

Broker 已授权当前登录会话并取得摄像头租约后，若同一设置的常驻 Vision 已启动且仍在加载，可以用该实例的 SID 启动本次 Capture。此时只打开设备。Vision 完成预热、模型文件核验和档案检查后，才向同一 Capture 请求第一帧。等待沿用原 1,200 ms 上限。如果预热失败、超时或实例变化，先释放提前启动的 Capture，再走原有路径。

`earlyCaptureLaunchMs` 记录提前启动 Capture 进程的调用耗时，`earlyCaptureLaunchedFromBeginMs` 和 `residentReadyObservedFromBeginMs` 是 Broker 观察到的里程碑。出现 `earlyCaptureAttachedFromBeginMs` 才表示认证确实复用了提前启动的 Capture。比较时以 `firstAnalysisFromBeginMs`、`taskToReadyMs` 为主，`visionFirstFetchMs` 可能随相机打开移到更早的阶段而缩短。常驻已就绪的样本可用作对照。
