# 预览图被 CSP 拦截的回归修复

日期：2026-10-27。基线 c0f6222。

异步预览将 JPEG 改为 data:image/jpeg;base64 传输，但 web/index.html 的 img-src 仍只有 self 和 blob，浏览器拒绝加载所有新预览图片。硬件和分析状态继续更新，UI 因图片解码失败而保持空白；解码失败被忽略，且 preview/capturing 状态缺少正确的无图占位文字，导致显示“摄像头尚未开启”。

修复仅在 img-src 增加 data，保留 default-src self、connect-src none、object-src none 及原有脚本限制。没有放开远程连接或内联脚本。

抽出生产图片解码函数，解码失败现在通过 Renderer 的错误回调报告。取消及旧会话的解码失败不触发错误提示，后续有效帧仍可恢复。活动会话没有画面时显示加载状态；解码失败显示本地化错误并清除旧画面。实际画面显示之前及预览异常期间禁用“开始采集”，保留关闭摄像头的操作。

## 验证

- 前端 33 项测试、TypeScript/Vite 生产构建通过。新增 CSP/传输格式契约、错误恢复、活动状态占位及浏览器图片回调清理检查。
- 原生 70 项测试通过，原生代码未修改。
- 无界面 Microsoft Edge 156.0.4314.42 执行生产 HTML 策略与生产 TypeScript 解码/Renderer 代码：旧策略触发 img-src 违规；新策略可解码并显示 64×36 和 36×64 的生成 JPEG；损坏图片产生明确错误。4 项浏览器检查通过。
- 浏览器验证没有开启摄像头、使用用户照片、截图、操作 Console 窗口或进行视觉验收。摄像头实测仍由用户完成。

常规 npm test 包含 CSP 契约检查。单独的非视觉浏览器复现脚本为 scripts/test-preview-csp.ps1，要求本地 Microsoft Edge、Node、项目 TypeScript，以及可解析的 Playwright Core（可通过 FACELOGIN_PLAYWRIGHT_PATH 指向已安装包）。脚本生成纯色测试图片，仅在临时测试环境中使用回环 HTTP；产品没有新增网络端口或依赖。

本机仅备份和更新 web、locales 资源，不替换 EXE/DLL，不重启服务，不修改注册状态、模型、人脸或账户配置。已打开窗口仍执行旧策略，需要先关闭摄像头和 Console，再重新打开安装目录中的 Console。
