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
