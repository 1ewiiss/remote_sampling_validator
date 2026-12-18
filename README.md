# Remote Sampling Validator

Remote Sampling Validator 是一个 Windows x64 桌面工具，用于遥感分类图的抽样、样本核验和精度评估。已有确认样本时，可用 **样本精度评估** 生成样本精度报告。有分类图和配套光谱影像时，可用 **土地覆盖精度评估** 生成样点、导入解译结果并计算面积加权精度。软件也支持批处理和旧版任务工程。

## 下载安装

[下载 v1.0.0（Windows x64）](https://github.com/1ewiiss/remote_sampling_validator/releases/tag/v1.0.0) · [中文 PDF 手册](https://github.com/1ewiiss/remote_sampling_validator/releases/download/v1.0.0/User-Manual-zh-CN.pdf) · [更新日志](CHANGELOG.md)

1. 登录有仓库读取权限的 GitHub 账号，在 Release 的 **Assets** 中下载 `Assemble-v1.0.0.cmd` 和全部五个以 `RSV-v1.0.0-win-x64-` 开头的 ZIP，分别为 App、Models、Runtime-1、Runtime-2、Runtime-3。保留原文件名，放到同一短路径目录，例如 `D:\RSV`。建议预留 15 GB 空间。
2. 可先用 PowerShell 的 `Get-FileHash .\Assemble-v1.0.0.cmd -Algorithm SHA256` 与 `SHA256SUMS.txt` 核对。双击组装脚本，自动校验五份 ZIP 并解压到新的 `RSV-v1.0.0` 目录。脚本不会覆盖已有安装。若单位限制脚本，核对校验值后将五份 ZIP 解压到同一个空目录，合并同名文件夹。
3. 双击目录中的 `Start-Seed47.cmd` 启动。演示文件另行下载并解压 `Example-Data.zip`。GitHub 自动生成的 Source code 压缩包供源码构建使用。

## 选择工作流程

| 你手头的数据 | 入口和操作说明 |
|---|---|
| 分类图和研究区，或已经抽取的样本 | [传统抽样、导入样本、人工确认及样本精度报告](src/docs/desktop_guide.md) |
| 多份栅格、矢量或样本 CSV | [批处理、输出保护及失败重试](src/docs/desktop_guide.md#5-批处理) |
| 土地覆盖分类图和配套 24 波段光谱 | [土地覆盖精度评估、解译工作簿及面积加权报告](src/docs/seed47_desktop_guide.md) |

## 土地覆盖精度评估快速开始

1. 拿到 Seed 47 便携包后，将整个发布目录复制到本机，双击 `Start-Seed47.cmd`。启动脚本会从包内加载 Qt 应用所用的私有 Python、worker 和冻结模型。
2. 打开 **土地覆盖精度评估**（Ctrl+7），选择 **土地覆盖分类图** 和与它对齐的 **24 波段光谱影像**，检查 **评估模型目录**。填写产品年份、产品图例和抽样参数，点击 **生成评估样点**。
3. 点击 **导出样点解译包…**，解压 ZIP。在 `interpretation.xlsx` 中填入参考地类并保存，点击 **导入解译结果…** 选择已填写的 `.xlsx` 工作簿。
4. 点击 **生成精度报告…**，完成后会打开“土地覆盖精度报告”预览。可导出 HTML 或 Excel，再用 **文件 → 保存任务** 保存工程进度。

当前桌面评估使用本地光谱 TIFF，离线运行时可将 **Google Earth Engine 项目 ID** 留空。具备 Google Earth Engine 项目权限时，开发者可以在 Python worker 中使用 `sample_gee` 获取光谱并抽样。

## 文档和构建入口

| 任务 | 文档 |
|---|---|
| 验证传统抽样、栅格掩膜、批处理输出和报告 | [Windows C++ 回归说明](packaging/windows/README.md#运行传统抽样和批处理回归) |
| 用 Visual Studio 构建 x64 版本并制作便携包 | [Windows x64 构建与发布](packaging/windows/README.md) |
| 运行协议样例和网格单测 | [Seed 47 worker 样例](tests/fixtures/seed47/README.md) |

Visual Studio 的源码入口是 [remote_sampling_validator.slnx](remote_sampling_validator.slnx)。发布包、冻结权重和第 18 天的验收样例需另行取得。`out/` 存放本机产物，克隆仓库后按需准备。
