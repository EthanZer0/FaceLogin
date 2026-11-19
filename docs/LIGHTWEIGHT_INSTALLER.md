# 轻量安装包与自定义目录

## 构建产物

| 产物 | 用途 |
| --- | --- |
| FaceLogin3Setup-lite-dev-unsigned.exe | 安装、升级和换盘。复用通过校验的当前模型。 |
| buffalo_l-facelogin-model.zip | 默认模型的独立离线包。 |
| antelopev2-facelogin-model.zip | 高精度模型的独立离线包。 |
| FaceLogin3Setup-full-dev-unsigned.exe | 自包含离线包。内置两套模型。 |

在原生和前端构建完成后，执行 scripts/package.ps1。默认使用 models/model-packs.lock.json 的包哈希生成轻量程序包，构建过程无需权重。附加 -AcceptModelTerms 会生成两套模型 ZIP、与它们配套的轻量程序包和完整安装包。附加 -LightOnly 可省略完整安装包。

传入 -ModelBaseUrl 时，安装器可从该 HTTPS 目录下载对应的 ZIP。该位置须提供与安装器内置哈希一致的文件。开发包默认提供离线选包。公开提供预训练权重及活体模型前须完成分发许可审核。

## 安装和迁移

- 默认路径是 Program Files\FaceLogin3。可选择本机固定 NTFS 磁盘上的专用目录，直接父目录应已存在且权限符合检查。例如可选 D:\FaceLogin3。
- 数据库、设置、日志和恢复备份位于 data\private，导入模型位于 data\models，Console 缓存在 data\webview 下按用户及权限隔离。旧包和完整包的内置模型可从安装根目录下的 bundled-models 复用。
- 安装成功后，64 位 HKLM\SOFTWARE\FaceLogin3\Installation 保存 InstallDir 和 Version。首次覆盖旧版时使用 Inno 的原安装记录。运行组件从实际 EXE 或 DLL 位置定位资源。
- 当前选用模型通过校验时跳过模型向导，否则选取相匹配的模型 ZIP。下载、暂存和校验发生在停止服务之前。
- 从旧版升级时在暂停服务后迁移数据库、模型、日志和恢复备份，原 ProgramData 数据保留。换盘时勾选「将现有安装迁移到新目录」，在核验新路径后切换服务和登录组件注册。旧目录保留作恢复来源，旧卸载器停用。
- 登录 DLL 被占用时，在替换前提示重启。请在重启并登录后重新运行安装器。卸载从当前有效目录移除产品组件，并保留 data。

## 安装路径诊断与修复

- 安装器会显示被拒绝的目录和具体原因。首次安装时，它会重新验证同一磁盘根下的 FaceLogin3 专用目录，并在可用时提供确认选项。
- 从更新后的安装目录启动 Console 时，它会对照机器级安装记录、Broker 服务和 Credential Provider 的位置。若安装目录被管理员改名或移动，旧路径已经不存在，且新目录和文件仍通过检查，可以确认后请求管理员修复。
- 安装成功时，部署助手把程序指纹和安装标识写入机器级安装记录，并在受保护数据目录保存对应标识。修复时重新比对这些记录，同时核对旧服务和 DLL 路径。修复不会主动启用原先未启用的 Provider。
- 旧快捷方式打不开时，可以直接从新目录双击 FaceLoginConsole.exe；也可以运行新版安装包，定位已移动的原目录。修复成功后可覆盖安装以重新生成包含新路径的卸载记录。仅通过 Console 修复时，原卸载记录会停用，避免删除旧路径中的文件。
- 登记指纹之前安装的版本需要先在原路径覆盖升级，再使用这项修复功能。管理员此前已手动移动这类安装时，可以先恢复原目录名。
