# Analyze 内部计时

2026-10-27，基于 5cc2588。为录入预览与采集阶段增加内部计时，默认不为登录/解锁认证输出这些数据，不改变图像处理、阈值、采样资格或模型。

## 计时边界

使用 C++ steady_clock 的毫秒小数时长，避免 GetTickCount64 对短阶段的粗粒度影响。顺序区间不重叠，单次调用的分段和等于内部 total。区间包含该阶段的线程调度等待，以及少量计时记录开销，代表墙钟耗时而非纯 CPU 时间。

| 字段 | 范围 |
|---|---|
| detectPreprocess | 图像缩放、填充、RGB/CHW 浮点 Tensor 转换，包含进入检测之前的少量检查 |
| detectSetup | ONNX 输入/输出名称、内存描述与输入 Tensor 包装准备 |
| detectInference | 检测网络 Session::Run 调用，包含运行选项构造等微小调用开销 |
| detectDecode | 检测输出尺寸检查、阈值过滤、候选框和五点解码 |
| detectNms | 候选排序与 NMS |
| alignment | 五点仿射估计与 112×112 裁剪 |
| quality | 灰度、Laplacian、均值与标准差计算 |
| recognition | 识别网络输入处理、推理、输出检查和归一化的整体时间 |
| liveness | 所选眨眼或静默反欺诈的整体处理，眨眼包括身份连续性检查 |
| other | 其余控制、状态组织、部分资源释放与尾部工作 |
| total | Analyze 入口至计时写入返回结果之前的总时间；不包括计时 JSON 的最终组织和返回拷贝 |

实际运行过的阶段才有字段。无人脸、多人或质量失败时缺少后续阶段；活体关闭时缺少 liveness。未执行不能解释为零耗时。抛出异常的调用没有完整计时结果，仍走原有错误处理。

## 传输与汇总

异步录入路径显式启用测量，产生 analysisTimings。Broker 通过固定字段和有限数值白名单转发为 overlayAnalysisTimings；原有展示白名单不因此开放任意 Worker 字段。

Console 依照独立分析序号汇总，每项最多 128 个样本，预览和采集分别命名。例如：

- previewDetectInferenceP50Ms / P95Ms / Samples
- previewAlignmentP50Ms、previewQualityP50Ms、previewTotalP50Ms
- captureDetectInferenceP50Ms、captureRecognitionP50Ms、captureLivenessP50Ms

通过既有本地 previewPerformance 诊断和 enrollment.performance 日志输出。没有保存照片、框坐标、地标、embedding 或凭据，没有联网。不同阶段可能拥有不同样本集合，各项百分位数不能直接相加。

## 验证

81 项原生测试、50 项前端测试通过，TypeScript、前端生产构建、原生构建与安装包编译通过。新测试覆盖不重叠区间、区间和与 total 一致、提前返回、禁用计时不读取时钟、预览/采集分组、未执行阶段缺失、展示/汇总白名单与敏感字段拒绝。

增加只读离线命令：

```
FaceLoginVision.exe --profile-image <image> <model-directory> [iterations]
```

只运行无活体的预览分析，输出状态和经过白名单的计时，不输出图像、位置或身份特征。迭代上限 64，每次标记 firstRun；首次模型加载不计入 Analyze，第一次推理应与热运行分开观察。

本地使用既有合成均匀 JPEG，各模型连续 16 次、排除首次后 15 次：

| 模型 | 检测预处理 P50 | 检测推理 P50 | 内部 total P50 |
|---|---:|---:|---:|
| buffalo_l | 3.65 ms | 152.08 ms | 155.94 ms |
| antelopev2 | 2.44 ms | 152.59 ms | 155.24 ms |

逐次校验了状态为 vision.noFace、区间和等于 total，预览不产生 recognition。原始输出见 out/analyze-model-probes.json。两组顺序运行，没有同时跑模型造成互相争抢。

这是命令行、正常线程优先级、无摄像头和 WebView 负载的空图结果。不能用于给实际有人脸的 234 ms 直接拆账，也不能推断对齐和质量检查消耗了差额；实机预览使用不同线程调度和并发负载。真实人脸分段、摄像头和视觉验收仍由用户完成。

## 下一次实机测试

安装更新后，打开录入预览，正对摄像头并适度移动约 20–30 秒，然后正常关闭摄像头，让会话汇总写入日志。读取该次 enrollment.performance 的 preview* 内部字段，即可得到实际环境下的内部耗时排名。采集阶段字段只有实际进入相应处理后才出现，不需要为了测预览而更改现有档案。
