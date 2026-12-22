# Remote Sampling Validator

Remote Sampling Validator 是一个 Windows x64 桌面工具，用于遥感分类图的抽样、样本核验和精度评估。当前开发分支尚未发布，启动即进入 **土地覆盖精度评估**：用分类图和 GEE 自动生成评估样点、自动打包解译材料、导入人工解译结果并计算面积加权精度。软件仍可打开旧版任务工程。

## 正式版 v1.0.0 下载安装

正式版使用本地 24 波段光谱影像，保留样本精度评估、土地覆盖精度评估及批处理入口。操作步骤见下方正式版中文手册。

[下载 v1.0.0（Windows x64）](https://github.com/1ewiiss/remote_sampling_validator/releases/tag/v1.0.0) · [中文 PDF 手册](https://github.com/1ewiiss/remote_sampling_validator/releases/download/v1.0.0/User-Manual-zh-CN.pdf) · [更新日志](CHANGELOG.md)

1. 登录有仓库读取权限的 GitHub 账号，在 Release 的 **Assets** 中下载 `Assemble-v1.0.0.cmd` 和全部五个以 `RSV-v1.0.0-win-x64-` 开头的 ZIP，分别为 App、Models、Runtime-1、Runtime-2、Runtime-3。保留原文件名，放到同一短路径目录，例如 `D:\RSV`。建议预留 15 GB 空间。
2. 可先用 PowerShell 的 `Get-FileHash .\Assemble-v1.0.0.cmd -Algorithm SHA256` 与 `SHA256SUMS.txt` 核对。双击组装脚本，自动校验五份 ZIP 并解压到新的 `RSV-v1.0.0` 目录。脚本不会覆盖已有安装。若单位限制脚本，核对校验值后将五份 ZIP 解压到同一个空目录，合并同名文件夹。
3. 双击目录中的 `Start-Seed47.cmd` 启动。演示文件另行下载并解压 `Example-Data.zip`。GitHub 自动生成的 Source code 压缩包供源码构建使用。

## 未发布开发版工作流程

本版只显示 **土地覆盖精度评估** 页面，原有任务首页、数据导入、抽样设计、样本确认、样本精度评估和批处理页签已隐藏。分类图、年份、图例和核验参数在同一页设置。完整说明见 [土地覆盖精度评估桌面指南](src/docs/seed47_desktop_guide.md)。

## 土地覆盖精度评估快速开始

1. 按 [Windows 构建与部署说明](packaging/windows/README.md) 从当前分支构建并准备开发版便携目录，用该目录中的 `Start-Seed47.cmd` 启动。下列步骤适用于改版后的程序。
2. 选择 **土地覆盖分类图**。软件会扫描全分辨率的有效地类编码并生成彩色图例；在名称栏补全地类名称，必要时点击色块调整配色或导入配色文件。填写产品年份、**Google Earth Engine 项目 ID**、目标样点数和核验参数。
3. 点击 **生成评估样点**。软件会依次连接并检查 GEE 授权、合成并下载光谱、计算误分类风险、执行 PPO 抽样，随后自动生成解译包。首次使用或授权失效时会打开浏览器引导登录；授权完成后自动继续。
4. 完成后点击 **打开解译包**，解压 ZIP 并填写 `interpretation.xlsx` 的“解译地类（下拉选择）”列。回到软件点击 **导入解译结果…**，再点击 **生成精度报告…** 预览和导出报告。
5. 用工具栏的 **保存工程** 保存进度。重新打开工程后会恢复图例、配色、样点、解译状态和报告状态；若只是打包失败，可点击 **重试打包**，不会重新下载或抽样。

采样默认值已内置：目标样点数 800、低风险上限 0.005、中风险上限 0.092537、低风险核验比例 1%、中风险核验比例 10%，高风险样点全部必填。冻结模型和抽样参数随安装包加载，界面不再要求选择模型目录、光谱文件或填写抽样种子。

## 文档和构建入口

| 任务 | 文档 |
|---|---|
| 验证传统抽样、栅格掩膜、批处理输出和报告 | [Windows C++ 回归说明](packaging/windows/README.md#运行传统抽样和批处理回归) |
| 用 Visual Studio 构建 x64 版本并制作便携包 | [Windows x64 构建与发布](packaging/windows/README.md) |
| 运行协议样例和网格单测 | [Seed 47 worker 样例](tests/fixtures/seed47/README.md) |

Visual Studio 的源码入口是 [remote_sampling_validator.slnx](remote_sampling_validator.slnx)。发布包、冻结权重和第 18 天的验收样例需另行取得。`out/` 存放本机产物，克隆仓库后按需准备。
