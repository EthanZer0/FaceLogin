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
