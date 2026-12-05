# 双模型离线安装包

日期：2026-10-27；基线 01c4d15。

## 交付行为

开发安装包内置 buffalo_l 与 antelopev2 的检测、识别、106 点地标及 InsightFace liveness addon 静默反欺诈模型。首次安装默认 buffalo_l，设置中可切换 antelopev2；运行时只加载选中的一套。切换识别权重后继续按原有兼容标识要求重新录入对应档案。

两套模型各自有完整 manifest，来源、压缩包 SHA-256 和 liveness.onnx 哈希固定在 models/catalog.json，文件级 SHA-256 同时锁定。打包从官方压缩包和固定 InsightFace addon release 生成专用 .deps/bundled-models 缓存，避免携带用户导入的自定义阈值或其他未固定文件。年龄、性别及不用的 3D 地标模型不打包。106 点模型支持眨眼模式；InsightFace liveness addon 随包安装，使用 RGB 80x80、五点对齐和 live probability 输出；产品默认阈值为 0.8，可在 Console 中按 0.05–0.99 调节，运行时保留 0.05 的硬下限。该 addon 的上游仓库未声明明确 LICENSE，分发前必须完成权重来源/许可审核；仍需用真实攻击样本校准。提供 liveness 模型时，眨眼模式会同时要求反欺诈通过，降低录制眨眼视频重放的风险。

检测器、106 点及 liveness 文件在两档模型中具有相同内容哈希。生成的 Inno 文件列表将它们指向同一源文件，利用 MergeDuplicateFiles 存储一次，并在安装时还原各模型要求的文件名。模型安装文件总量为 481,926,636 字节，实际不重复权重为 458,487,915 字节（以最终打包输出为准）。

## 路径、升级与卸载

- 内置模型由安装器放在 Program Files/FaceLogin3/bundled-models/<id>，受程序目录权限保护，列入安装器文件清单。
- 用户导入模型继续位于 ProgramData/FaceLogin3/models/<id>，优先于内置版本。升级保留这些目录、当前模型选择和已有档案；如果导入包损坏，报告具体错误，不悄悄切换权重。
- Broker 的配置、档案兼容性检查和模型激活均使用相同的路径解析，首次使用无需另外导入内置包。
- 安装更新前，从安装器临时目录运行新部署辅助程序，仅暂停 v3 服务，以释放模型和摄像头 Worker；不注销 Provider、不操作 LogonUI、不更改旧版组件状态。验证两套内置模型后再安装/启动服务。中途失败或取消时，若原服务曾运行，尝试恢复运行。
- 开发安装包仍不自动启用登录组件。安装后可在 Console 中录入，再使用“部署并启用”。
- 卸载沿用现有恢复流程，并删除安装清单管理的内置权重；ProgramData 中的用户档案、导入模型及旧版资源继续保留。

## 许可与构建

上游仅将预训练权重提供为非商业研究用途，FaceLogin 的 MIT 许可不覆盖这些权重。安装器展示 models/MODEL_TERMS.txt，安装后保留条款、第三方说明和文件哈希清单。仅打包文件不会扩展使用或分发权利，面向公众的常规产品使用和商用授权仍需另行确认。

```powershell
./scripts/build.ps1
./scripts/package.ps1 -AcceptModelTerms
```

打包在缺失、篡改或许可信息异常时失败；模型校验要求每个包同时具有 detector、recognizer、landmark 和 liveness。GitHub Actions 使用相同哈希锁定与明确的模型条款参数，并上传 dist/models.json。签名、SAC、模型授权及实际账户等发布门槛继续由 ../../validation/acceptance.json 控制，本轮不将其改为通过。

## 验证及边界

- 原生 95 项测试、前端 55 项测试、构建及正式脚本打包通过。模型测试覆盖首次离线解析、升级保留导入模型、缺失/损坏包、非法模型 ID/错标目录，以及 liveness addon 文件/阈值校验、80x80 RGB 输入和 blink 状态机。
- 使用相同模型文件列表另外编译 ModelsVerification 测试安装器，静默解包到独立 out/model-payload-* 目录，校验全部权重及两份 manifest，退出码为 0。此编译模式禁用产品文件、服务、登录组件、快捷方式及卸载注册操作，不是发给用户的安装包。
- 从解包后的两套模型分别实际创建 ONNX Runtime 会话，并对生成的纯色 JPEG 执行检测，均返回 vision.noFace。没有摄像头、用户照片或实际人脸识别测试。
- 模型文件独立解包验证不等同于正式安装器的系统集成、升级中断、卸载及 Windows 账户登录验收；这些实机矩阵仍待验证。
- 本轮没有执行正式安装包、prepare-upgrade、resume-service、install、deploy 或 recover；现有服务、注册状态、模型和用户档案未修改。请运行新安装包应用此次更新。
