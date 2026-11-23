# 开机自动识别生命周期改进

## 范围

保留 Kernel-Boot 事件 27、BootType 0/1、启动记录去重、首次基线、注销登录入口及一次性领取机制。
不改识别、活体、账户验证、凭据打包或普通 Win+L 按键触发规则。
原版目录保持原样，本轮代码仅位于 FaceLoginRewrite。

## 状态与触发

LoginActivation 分开维护登录入口分类、一次性资格、已授权待启动、当前自动尝试和磁贴选择状态。
领取资格不再清除入口分类；同一代入口的重新枚举保留上下文，失败后不因入口仍有效而重试。
同一场景内的新入口或活动控制台变化会取消旧尝试；入口完成会取消尚未提交的旧结果。
提交给 Windows 的凭据不能撤回，继续等待 Windows 完成验证。

磁贴分为尚未收到选中回调、已选中、已明确取消选中三种状态。
开机自动路径可以在 Advise 完成后、首次 SetSelected 之前开始，但必须领取当前入口资格、
处于本进程所属的活动控制台、没有其他尝试且从未明确取消选中。
实际 StartTask 再次检查授权、事件绑定及激活代次，避免启动前的并发解绑或取消。
资格领取使用现有 ClaimAutomaticAttempt 服务接口：Broker 校验 coldBootAuto 设置、
客户端系统身份/会话和活动控制台后才执行一次性领取。Provider 在 IPC 前预留本地领取状态，
避免重复回调并发领取；IPC 不持有 control_，返回后再检查入口、撤销代次、尝试编号及等待状态；迟到领取结果不能在取消选中再选回后重新授权。
服务不可用或拒绝时，本次入口不会因界面重新绑定而循环领取，等待明确操作。
普通按键/手动路径仍要求选中；明确取消选中后重新选中同一入口不再自动开始。

GetSerialization 不再通过自行调用 SetSelected 来假定磁贴已选中。
后续空白界面修正：打包前后检查事件绑定、激活代次，以及真实选中或有效的开机入口交互资格。
自动登录不再强制要求 Windows 先调用 SetSelected；未授权和明确取消选中的路径仍被拒绝。
提前完成识别时可以通知 Windows 选择磁贴；首次实际选中后重新安排成功反馈结束的提交通知。
成功反馈有效期规则保持原样，不会在尚未选中时提前消耗成功动画的等待状态。

## 界面重绑定

Advise/UnAdvise 只管理回调、输入和呈现，不改变认证尝试，不延长 Ready 的 5 秒有效期，
不清除等待 ReportResult 的提交信息。重新绑定可以重新发布 Ready 通知，但 Consume 仍只允许一次。
主动取消、明确取消选中和 Shutdown 负责结束尝试；失败/超时等待明确输入重试。
开机流程的自动标志仅用于首次授权及正在进行/Ready 的自动尝试；Failed/Cancelled/Submitted/Completed 不重新启动。

## 诊断

Provider 从自身 DLL 所在目录定位 `data/private/logs/provider.jsonl`，不能使用 LogonUI.exe 的 System32 目录。
仅使用安装时已建立的受保护日志目录，不自动创建目录。日志超过 2 MiB 轮转为 `.1`。
日志写入为尽力而为，跨进程锁只尝试立即获取，失败跳过；错误不传播到登录逻辑。
本地文件写入仍有少量 I/O 开销；不逐帧记录、不 FlushFileBuffers，状态和重复原因均去重。

事件包括 provider.entry/claim/started/advise/unadvise/selected/deselected/phase/notify/serialization/report/shutdown。
字段为固定原因、PID、凭据对象序号、进程会话、入口 generation/会话、attempt、phase、activation、
选中/绑定/授权布尔值、单调毫秒时间及 UTC 时间，不包含用户名、SID、密码、照片、embedding 或内存地址。
phase 数字对应 Waiting=0、Recognizing=1、Ready=2、Submitted=3、Failed=4、Cancelled=5、Completed=6。
Provider 本地 attempt 与 Broker request/attempt 不保证数字相同；结合进程、会话、入口与时间顺序分析。

管理员日志诊断响应及 Console JSON 导出新增 `providerEvents`，最多保留最近 100 条；
普通用户响应不包含该字段。Provider 诊断不混入用户界面的服务事件列表，避免堆砌技术信息。
需要更长窗口时另行收集 provider.jsonl 和 provider.jsonl.1，与 broker.jsonl 对照。

## 自动检查与实机验收

新增 12 项测试覆盖首次选中前启动、单次授权、重枚举阶段保持、失败不自动重试、
取消选中后不自动恢复、拒绝领取不循环、无入口/错误场景/错误会话/已领取、入口完成与更新、
忙碌拒绝重复开始、Ready 有效期不延长及诊断字段白名单。既有实际 DLL 重绑定和序列化保护测试继续运行。
这些是策略、运行时和 DLL 的自动检查，不等同于真实 Windows 启动与认证已经通过。

用户更新安装后复测：

1. 普通 Win+L，立即按键识别；检查成功反馈及解锁，不应自行开启摄像头。
2. 识别中切换密码/PIN，再选回人脸：不自动重启，按键可重试。
3. 失败或超时：保持具体原因，不循环启动摄像头。
4. 下次方便时测试完整重启、快速启动及注销后的首次登录，每次只自动启动一次。
5. 普通睡眠和休眠恢复不应被此次改动额外授权；服务重启不应被当作新开机。
6. 若成功图案出现却不解锁，以管理员身份导出诊断，核对 provider.notify、serialization 和 report。

待用户 Windows 实机验收。此轮不自动安装、不锁屏、不注销、不重启、不修改真实档案或认证配置。

自动化结果：Release 原生构建与全部 162 项 CTest 通过，未发现 C/C++ 编译警告或错误；
70 项前端测试、TypeScript 检查及 Vite 生产构建通过。
记录位于 `out/automatic-entry-build.log`、`out/native-tests.xml`、
`out/automatic-entry-web-tests.log` 和 `out/automatic-entry-web-build.log`。
开发安装包为未签名产物，不代表签名发布或真实 Windows 认证验收已经完成。

## 2026-11-23 14:50 启动空白回归

日志原始时间为 UTC 06:50，本地时间为 14:50。BootType=1，为快速启动路径。
14:50:37 Broker 允许领取入口 35，Provider PID 44252 启动自动尝试，
随后 Windows 直接调用 GetSerialization，记录 notSelected；此时没有 SetSelected。
直到 14:50:57 超时，selected 一直为 false。第一次 SetSelected 出现在 14:51:03。
因此初版在允许提前启动的同时，仍将显示、输入和提交全部绑定到 selected 的假设不成立。
微软 GetCredentialCount 文档说明自动登录会立即调用默认磁贴的 GetSerialization：
https://learn.microsoft.com/en-us/windows/win32/api/credentialprovider/nf-credentialprovider-icredentialprovider-getcredentialcount

引入 entrySurface：仅在服务成功授权且该次自动尝试实际启动后建立，入口完成/更新或明确取消选中即清除。
由真实选中或该交互资格统一控制动画、原生回退、输入、成功反馈、Ready 通知和序列化。
未领取、领取被拒、仅有入口标记、未知/无效场景均不能获得该资格。
人工重试不恢复自动启动资格，但在未切走的同一有效开机入口中保留失败反馈与输入能力。
GetSerialization 不自行调用 SetSelected；打包前后仍校验资格、绑定和 activation，Broker 的 SID/会话验证不变。
诊断新增 surfaceActive，可与 selected 对照。

另有独立的 Worker 超时：14:50:57 记录 ipc.timeout;worker.exit=259、sessionStopFailed 和 vision.timeout；
14:50:58 常驻模型重建。现有数据不能证明是没有检测到人脸、模型慢或恢复后的设备/进程阻塞。
未调整时间预算或盲目重试；auth.workerFailed 新增 stage、resident、framesReceived、elapsedMs、
request/attempt/session，以区分后续首次帧和中途阻塞。此超时根因尚未确认，不能宣告修复。

新增三项开机无 SetSelected 的交互/提交、失败重试、入口失效测试，并更新诊断字段白名单。
本次原生 Release 构建及 165 项 CTest 全部通过；记录 out/boot-blank-build.log。
实机图案显示、成功提交与快速启动 Worker 恢复仍需用户更新后复测。
