# Console 高密度重设计 — 2026-11-14

## 范围

本轮重新设计 Console 的壳层、录入、档案、设置和诊断页面，不改 Broker、Provider、Vision、Capture、数据库或认证协议。

设计依据是当前 `web/src/App.vue` 与 `web/src/style.css`。`../../validation/evidence/console.png`（2026-10-18）和 `../../validation/evidence/console-enrollment.png`（2026-10-25）是旧版截图，不代表本轮 UI。

## 主要变化

- 顶栏压缩到 44 DIP：品牌、四个页面标签、服务状态和版本合并为一行。
- 页内标题压缩到 32 DIP 工具条，移除重复副标题和大段说明。
- 录入页改为预览 + 状态侧栏：
  - 状态、有效帧、分辨率、设备、模型、活体、可用档案集中显示。
  - 采集完成后名称、重拍、保存留在侧栏，避免页面底部跳变。
  - 删除待机页的大段隐私说明，帮助内容仍可点击查看。
- 档案页改为紧凑表格：
  - 账户、可用数量、更新密码合并成一行。
  - 行高约 45 DIP，重命名和删除使用带标签的图标按钮。
- 设置页改为双栏面板：
  - 摄像头、识别模型、登录与验证、界面四块。
  - 设置行约 36 DIP，解释进入现有帮助浮层。
- 反欺诈阈值从数字输入框改为滑块：
  - 范围 `0.05–0.99`，步长 `0.01`，默认 `0.80`。
  - 显示当前值、默认标记、低于默认值警告和恢复默认操作。
  - 支持方向键、Page Up/Page Down、Home/End。
  - 活体关闭时隐藏；眨眼模式仍显示并继续校验反欺诈分数。
- 诊断页改为 KPI 行 + 日志/维护双栏：
  - Broker、模型、档案、推理状态集中显示。
  - 日志过滤器改为分段控件。
  - 部署、恢复、技术详情进入右侧栏。
- 新增 `UiSlider.vue` 和 `UiSegmented.vue`；滑块边界/步长计算放入 `controls.ts` 并有 Vitest 覆盖。

## 验证

自动检查：

- `npm run build`：通过（Vue TypeScript + Vite）。
- `npm test`：11 个测试文件、56 项测试通过。
- `scripts/build.ps1 -SkipBootstrap`：原生 98/98 通过。
- Mock 桥接浏览器检查：
  - 800×800：录入、档案、设置、诊断四个页面（窗口客户区已从 880 收紧到 800）。
  - 600×800：录入侧栏下移，设置单列，无横向溢出。
  - 600×400：设置页内容滚动，保存栏保持底部，无横向溢出。
  - 中文、英文、韩文：长标签未出现横向溢出。
  - 滑块：默认 0.80、输入 0.65、低于默认值提示、恢复默认、方向键降低一档。
  - 模型与活体分段控件：切换选中状态、眨眼模式保留阈值、关闭活体隐藏阈值。
  - 诊断日志：状态行独立显示，不再与事件名粘连。

截图：

- `../../validation/evidence/console-density-enroll.png`
- `../../validation/evidence/console-density-faces.png`
- `../../validation/evidence/console-density-settings.png`
- `../../validation/evidence/console-density-settings-en.png`
- `../../validation/evidence/console-density-settings-narrow.png`
- `../../validation/evidence/console-density-diagnostics.png`

这些截图来自本地 mock 桥接，目的是检查布局和交互状态，不是真实服务/摄像头验收。

## 交付

- 安装包：`dist/FaceLogin3Setup-dev-unsigned.exe`
- 大小：417,577,029 bytes
- SHA-256：`fb01039fb1aab752d0e9f17c852ec95dd47e68a2a76425843b6b790ca35c2d38`
- 已静默安装并执行 `FaceLoginDeploy.exe deploy`，退出码 0。
- 安装目录 `web/index.html` 与构建输出一致；`locales/*.json` 已同步。
- Broker Health：`modelReady=true`、`livenessReady=true`、`workerInferenceReady=true`。

## 仍需实机验收

- 从安装目录关闭并重新打开 Console，确认真实 WebView2 加载新资源。
- 真实摄像头录入、采集中、完成、保存和重拍状态。
- 真实设置保存、阈值写入数据库并在重新打开后恢复。
- 100%/125%/150%/200%/250% DPI 和多显示器切换。
- 真实摄像头设备刷新、错误和离线状态。
- 本轮未测试真实 Windows 登录或人脸认证。
