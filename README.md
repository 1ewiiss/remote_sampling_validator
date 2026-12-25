# Remote Sampling Validator

**RSV v1.0.1 · Windows x64 · 土地覆盖精度评估**

从单波段分类图生成评估样点，导出 KML 和 Excel 解译包，导入人工判读结果后计算面积加权精度。新抽样通过 Google Earth Engine（GEE）获取光谱，需要联网、已授权的账号和有访问权限的项目，会使用项目配额。

[下载 v1.0.1](https://github.com/1ewiiss/remote_sampling_validator/releases/tag/v1.0.1) · [中文手册](https://github.com/1ewiiss/remote_sampling_validator/releases/download/v1.0.1/User-Manual-zh-CN.pdf) · [示例数据](https://github.com/1ewiiss/remote_sampling_validator/releases/download/v1.0.1/Example-Data.zip) · [更新日志](CHANGELOG.md)

## 下载安装

程序已包含 Qt、GDAL、Python 运行环境和冻结模型。GitHub 安装文件约 3.4 GB，建议预留 15 GB 磁盘空间。

1. 在发布页的 **Assets** 中下载下列六个文件，保留原文件名，放到同一个空目录，例如 `D:\RSV`。不要混用不同版本的文件。

   ```text
   Assemble-v1.0.1.cmd
   RSV-v1.0.1-win-x64-App.zip
   RSV-v1.0.1-win-x64-Models.zip
   RSV-v1.0.1-win-x64-Runtime-1.zip
   RSV-v1.0.1-win-x64-Runtime-2.zip
   RSV-v1.0.1-win-x64-Runtime-3.zip
   ```

2. 在下载目录打开 PowerShell，运行 `Get-FileHash .\Assemble-v1.0.1.cmd -Algorithm SHA256`，与发布页的脚本校验值核对。软件尚未进行商业代码签名。
3. 双击 `Assemble-v1.0.1.cmd`。脚本校验五份 ZIP 并组装到新的 `RSV-v1.0.1` 文件夹。已有同名目录时，请换用空目录。若无法运行脚本，可对照 [SHA256SUMS.txt](https://github.com/1ewiiss/remote_sampling_validator/releases/download/v1.0.1/SHA256SUMS.txt) 核验各文件，再将五份 ZIP 解压到同一空目录，合并同名文件夹。
4. 进入组装好的目录，双击 `Start-Seed47.cmd`。请保留整个目录结构。GitHub 自动生成的 Source code 压缩包仅供源码构建使用。

如果拿到的是已经合并的单个完整 ZIP，直接完整解压并运行其中的 `Start-Seed47.cmd`，无需再下载分包或执行组装脚本。

## 土地覆盖精度评估快速开始

1. 启动后自动创建未命名任务。在 **产品信息 → 分类图** 选择带坐标系的单波段分类 GeoTIFF。等待扫描完成，补全唯一的地类名称，点击色块改色或导入配色文件。使用示例时，先解压 `Example-Data.zip`，选择示例分类图，导入 `palette.json`，年份填 `2018`。
2. 确认年份、GEE 项目 ID、目标样点数和核验参数。
3. 点击 **生成评估样点**。软件会依次连接并检查 GEE 授权、合成并下载光谱、计算误分类风险、执行 PPO 抽样，随后自动生成解译包。首次使用或授权失效时会打开浏览器引导登录；授权完成后自动继续。
4. 完成后点击 **打开解译包**，解压 ZIP 并填写 `interpretation.xlsx` 的“解译地类（下拉选择）”列。回到软件点击 **导入解译结果…**，再点击 **生成精度报告…** 预览和导出报告。
5. 用工具栏的 **保存工程** 保存进度。重新打开工程后会恢复图例、配色、样点、解译状态和报告状态；若只是打包失败，可点击 **重试打包**，不会重新下载或抽样。

采样默认值已内置：目标样点数 800、低风险上限 0.005、中风险上限 0.092537、低风险核验比例 1%、中风险核验比例 10%，高风险样点全部必填。冻结模型和抽样参数随安装包加载，界面不再要求选择模型目录、光谱文件或填写抽样种子。

## 旧工程与历史版本

v1.0.1 启动后只显示土地覆盖精度评估页面。请先备份旧工程，保留外部输入和模型路径，再打开工程副本。旧工程保留已有样点、核验名单与历史成果。旧英文工作簿按编码导入，新中文工作簿按名称导入，不能混用。

需要使用传统抽样、样本精度评估、批处理或本地光谱界面时，请参阅 [v1.0.0 历史发布页](https://github.com/1ewiiss/remote_sampling_validator/releases/tag/v1.0.0) 和 [传统流程指南](src/docs/desktop_guide.md)。

## 文档和构建入口

| 任务 | 文档 |
|---|---|
| 设置参数、解译样点、导出面积加权报告 | [v1.0.1 桌面指南](src/docs/seed47_desktop_guide.md) |
| 验证传统抽样、栅格掩膜、批处理输出和报告 | [Windows C++ 回归说明](packaging/windows/README.md#运行传统抽样和批处理回归) |
| 用 Visual Studio 构建 x64 版本并制作便携包 | [Windows x64 构建与发布](packaging/windows/README.md) |
| 运行协议样例和网格单测 | [Seed 47 worker 样例](tests/fixtures/seed47/README.md) |

Visual Studio 的源码入口是 [remote_sampling_validator.slnx](remote_sampling_validator.slnx)。冻结模型和私有运行环境随发行包分发。`out/` 存放本机构建和验收产物，克隆源码后按需准备。
