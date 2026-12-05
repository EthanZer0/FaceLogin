# FaceLogin 3.0 发布准备与发布流程

目标仓库：<https://github.com/EthanZer0/FaceLogin>

## 当前发布状态

**3.0.0 目前是未签名预览候选，不是生产验收版本。**

可以在 GitHub 上准备 draft/prerelease，但在以下条件全部满足前，不应发布为稳定版：

- `validation/acceptance.json` 的所有真实账户、摄像头、活体、性能、安装回滚和 DPI 项目通过；
- 选择并接入代码签名证书，最终 EXE/DLL/安装包/卸载器签名有效；
- InsightFace 模型权重和 liveness addon 的公开分发权利完成审核；
- `SAC signed distribution` 和实际 Windows 登录/解锁验收完成。

GitHub 仓库的 `main` 分支仍是 2.x 历史；3.0 是从独立初始提交开始的实现，**不要用 force-push 覆盖 `main`，也不要把无关历史直接合并进 2.x**。发布准备使用独立分支：

```text
codex/rewrite-v3  ->  release/v3.0.0  ->  tag v3.0.0
```

2.x 的标签和分支继续保留。3.0 稳定后再由维护者决定是否将 3.0 设为默认分支。

当前本地准备分支：

```text
release/v3.0.0
```

推送前先确认远端认证和分支保护策略：

```powershell
git push -u origin release/v3.0.0
```

Release workflow 的 `workflow_dispatch` 可以在指定提交上创建 `v3.0.0` 标签和 draft release。若手工创建标签，等最终产物和验收通过后再执行：

```powershell
git tag -a v3.0.0 -m "FaceLogin 3.0.0"
git push origin v3.0.0
```

## 本地准备

远端：

```powershell
git remote add origin https://github.com/EthanZer0/FaceLogin.git
git fetch origin --tags
```

当前本地分支包含完整的 3.0 工作树。提交前先确认没有把以下内容加入版本库：

```text
out/
dist/
.deps/
web/node_modules/
web/dist/
*.onnx
*.sqlite*
运行时截图/本地日志
```

检查：

```powershell
git status --short
git diff --check
git diff --ignore-space-at-eol --stat
```

## 版本和构建

版本由这些位置共同决定：

| 位置 | 值 |
| --- | --- |
| `CMakeLists.txt` | `3.0.0` |
| `installer/FaceLogin.iss` | `3.0.0` |
| `scripts/package.ps1` | 默认 `3.0.0` |
| Console/Broker 显示版本 | `3.0.0` |
| Git tag | `v3.0.0` |

发布候选构建：

```powershell
./scripts/build.ps1

Push-Location web
npm test
npm run build
Pop-Location

./scripts/get-inno.ps1
./scripts/package.ps1
```

产物：

```text
dist/FaceLogin3Setup-lite-dev-unsigned.exe
dist/binaries.json
dist/notices/
```

`-AcceptModelTerms` 会额外生成模型 ZIP 和完整离线安装包。**完整包包含预训练权重，当前不得作为公开 GitHub Release 资产上传**，除非模型分发许可已经完成审核。

## 正式签名（具备证书后）

证书必须已安装并带私钥，或通过受支持的 HSM/Trusted Signing 使用。不要提交 PFX。

```powershell
./scripts/package.ps1 -Release `
  -CertificateThumbprint <40位十六进制证书指纹> `
  -AcceptModelTerms
```

`-Release` 当前还有两个门禁：

1. `validation/acceptance.json` 必须全部为 `passed`；
2. `out/build/bin/Release` 下所有分发的 `.exe/.dll` 必须有有效签名。

`scripts/package.ps1` 已把 `fl_tests.exe`、`fl_preview_bench.exe` 和 `FaceLoginWindowFrameProbe.exe` 排除在安装负载、`binaries.json` 和 Release 签名校验之外；`installer/FaceLogin.iss` 只显式安装五个产品 EXE、Provider DLL 和运行库。若要单独分发这些诊断/测试工具，必须另行签名并记录对应清单。

签名验证：

```powershell
Get-ChildItem .\out\build\bin\Release -File |
  Where-Object { $_.Extension -in '.exe','.dll' } |
  ForEach-Object { Get-AuthenticodeSignature $_.FullName }

signtool verify /pa /all /v .\dist\FaceLogin3Setup.exe
```

签名只解决发布者身份和部分 SmartScreen 信任，不保证 Defender 一定不误报。新 OV 证书仍可能需要信誉积累；EV/Trusted Signing 通常更友好。

## GitHub Release 草案

发布工作流：`.github/workflows/release.yml`

在 Actions 中手动运行 `Release candidate`，输入：

```text
tag: v3.0.0
```

工作流会：

1. 构建和运行原生/前端测试；
2. 构建 **轻量未签名** 安装包；
3. 生成 `SHA256SUMS.txt`；
4. 创建 **draft + prerelease**，上传安装包、校验和与二进制清单；
5. 不自动上传完整模型包，不自动发布为 stable。

复核后，在 GitHub Release 页面填写发布说明并手动发布。

## 发布前阻断项

当前必须明确保留为未完成：

- `validation/acceptance.json`：真实账户、真实锁屏、摄像头、活体、回滚、DPI 仍未完成；
- 代码签名证书未提供，当前产物为 `NotSigned`；
- InsightFace 模型及 liveness addon 的再分发许可未确认；
- 真实 Windows 登录/解锁接受结果未纳入本版本；
- 3.0 与远端 2.x 历史无共同祖先，不能按普通 PR 合并。

发布说明应使用 `docs/RELEASE_NOTES_3.0.0.md` 的已知限制段落，不得把“测试通过”写成“Windows 登录已验收”。
