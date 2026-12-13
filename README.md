# Remote Sampling Validator

Remote Sampling Validator 是一个 Windows x64 桌面工具，用于遥感分类图的抽样、样本核验和精度评价。已有工作流包括数据导入、抽样设计、样本确认、精度评价和批处理，也可以打开旧版任务工程。

## 快速开始

1. 拿到 Seed 47 便携包后，将整个发布目录复制到本机，双击 `Start-Seed47.cmd`。启动脚本会从包内加载 Qt 应用所用的私有 Python、worker 和冻结模型。
2. 打开 **Seed 47 评估**，选择单波段分类 GeoTIFF 和与它对齐的 24 波段光谱 GeoTIFF。输入年份、图例及抽样参数，然后点击 **运行本地评估**。
3. 导出 KML 和解译工作簿，填入参考地类并回填。可以在软件中预览面积加权精度报告，导出 HTML 或 Excel，并将进度保存到任务 JSON。

当前桌面评估使用本地光谱 TIFF，离线运行时可将 **GEE 项目 ID** 留空。具备 Google Earth Engine 项目权限时，开发者可以在 Python worker 中使用 `sample_gee` 获取光谱并抽样。

## 文档和构建入口

| 任务 | 文档 |
|---|---|
| 配置评估、回填解译工作簿、检查精度报告 | [Seed 47 桌面使用与手测](src/docs/seed47_desktop_guide.md) |
| 用 Visual Studio 构建 x64 版本并制作便携包 | [Windows x64 构建与发布](packaging/windows/README.md) |
| 运行协议样例和网格单测 | [Seed 47 worker 样例](tests/fixtures/seed47/README.md) |

Visual Studio 的源码入口是 [remote_sampling_validator.slnx](remote_sampling_validator.slnx)。发布包、冻结权重和第 18 天的验收样例需另行取得。`out/` 存放本机产物，克隆仓库后按需准备。
