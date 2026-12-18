# Windows x64 构建与发布

已有便携包时，直接从完整发布目录双击 `Start-Seed47.cmd`。桌面操作见 [传统抽样、样本精度评估与批处理使用指南](../../src/docs/desktop_guide.md) 和 [土地覆盖精度评估桌面指南](../../src/docs/seed47_desktop_guide.md)。

## 从源码构建

1. 准备 Visual Studio 的 C++ 桌面开发工具、Windows SDK、MSVC v142（工程固定 `14.29.30133`）和 Qt Visual Studio Tools。注册 Qt 5.15.2 的 `msvc2019_64` 套件，名称与 [工程文件](../../remote_sampling_validator.vcxproj) 中的 `5.15.2_msvc2019_64` 一致。
2. 先用 [vcpkg manifest](../../vcpkg.json) 安装 GDAL 和 PROJ。当前工程启用 Manifest，并将 `VcpkgManifestInstall` 设为 `false`。在仓库根目录执行以下命令，按本机安装替换 `vcpkg.exe` 的路径。

   ```powershell
   & '<vcpkg 安装目录>\vcpkg.exe' install --triplet=x64-windows-v142 --host-triplet=x64-windows-v142 --x-install-root=vcpkg_installed
   ```

3. 打开 [解决方案](../../remote_sampling_validator.slnx)，生成 `Release|x64`。若 vcpkg 安装位置与工程默认值不同，在本机构建设置中指定 `VcpkgRoot`。保留 `VcpkgApplocalDeps`，让依赖 DLL 与 `remote_sampling_validator.exe` 一起输出。

## 运行传统抽样和批处理回归

在已加载 x64 MSVC v142 环境的 PowerShell 中，从仓库根目录执行。按本机安装位置调整 Qt 路径，测试输出使用独立目录。

```powershell
.\tests\fixtures\legacy_sampling\run.ps1 `
    -QtRoot 'C:\Qt\5.15.2\msvc2019_64' `
    -VcpkgTripletDirectory '.\vcpkg_installed\x64-windows-v142' `
    -OutputDirectory ("out/regression-" + (Get-Date -Format yyyyMMdd-HHmmss))
```

回归覆盖传统抽样错误传播、NoData 和掩膜、批处理 CSV 统计、输入输出冲突、Shapefile 组件及 GeoPackage 回退保护。桌面验收时，请在独立副本中重开工程，只切换页签再关闭，确认不出现未保存提示。将同一份 CSV 的报告任务在新工程中指向已使用的输出目录，核对默认取消保留旧报告、明确确认后才替换。

## 制作便携包

使用已按 [锁定依赖](../../python/seed47/requirements-lock.txt) 配置的 Windows AMD64 Python `3.10.19` 完整前缀。打包脚本需要其中的 `python.exe`、`python310.dll`、`LICENSE_PYTHON.txt`、`DLLs`、`Lib` 和 `Library/bin`。准备解压后的 `Seed47_Model_Handoff` 模型目录，其中的清单和权重需与 Seed 47 checkpoint `30400` 一致。

在仓库根目录运行，目标目录须尚未创建，且位于各输入目录之外。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File packaging/windows/Stage-Seed47.ps1 `
    -BuildDirectory '<Release 输出目录>' `
    -QtBinDirectory '<Qt 的 bin 目录>' `
    -VcpkgTripletDirectory '<vcpkg_installed/x64-windows-v142>' `
    -CrtDirectory '<x64/Microsoft.VC142.CRT>' `
    -PythonDirectory '<已锁定的 Python 前缀>' `
    -ModelDirectory '<已解压的 Seed47_Model_Handoff>' `
    -Destination '<尚未创建的本机发布目录>'
```

脚本会检查模型清单、权重大小和 SHA-256，部署 Qt 平台插件、GDAL/PROJ 数据、Python worker 和私有解释器，并校验 Python 依赖及 EPSG:32647 坐标系。

## 生成 v1.0.0 发布附件

本节供维护者使用。安装已发布的便携版请看[下载安装](../../README.md#下载安装)。

1. 在新的输出目录完成上述部署。脚本只从模型清单选取推理代码、依赖说明和模型文件，并逐项校验原始哈希。不要将原始交接目录、凭证、开发日志或测试程序直接打包。
2. 在部署目录根部放置中文快速入门 `README-zh-CN.txt` 和仓库中的 `CHANGELOG.md`。将两份桌面指南和 `User-Manual-zh-CN.pdf` 放入 `docs`，把指向包外文件的相对链接换成对应版本的仓库链接。将本目录的 `THIRD-PARTY-NOTICES.txt` 和对应版本的 Qt 许可文本（`Qt-LICENSE`、`Qt-LGPLv3.txt`、`Qt-COPYING.GPLv3`）放入部署目录的 `licenses`，保留已有的依赖版权文件。
3. 在部署目录外新建附件目录。放入同一份 PDF 和单独的 `Example-Data.zip`。样例 ZIP 内的 `Example-Data` 目录包含 `47RPQ_05-demo.tif`、`sample-gee-24.tif`、`legend.txt` 和复现说明 `README-zh-CN.txt`，具体参数见[演示指南](../../src/docs/seed47_desktop_guide.md#5-复现-800-点演示)。
4. 从仓库根目录使用 Python 3.10 或更高版本执行以下命令。脚本仅使用标准库，拒绝覆盖已存在的同名输出。五份 ZIP 按文件拆分，单个 ZIP 必须小于 2 GiB。

```powershell
python -B packaging/windows/Make-Release.py '<部署目录>' '<附件目录>'
```

5. 将九个附件复制到独立的验收目录。双击 `Assemble-v1.0.0.cmd`，确认校验和解压成功，再按下节验收。自动化时可传入 `/quiet` 取消退出前的按键等待，退出码为 0 表示成功。另测文件损坏和安装目录已存在时拒绝组装。
6. 仅向有分发授权的私有仓库发布。用 `SHA256SUMS.txt` 核对五份程序与运行环境 ZIP、组装脚本、PDF 和样例 ZIP，另行比对校验清单本身的 SHA-256。任何一份安装 ZIP 变化后都要重新生成组装脚本和校验清单，再复核草稿内的九份正式附件。

## 部署和验收

- 复制整个发布目录到目标 Windows x64 机器，用 `Start-Seed47.cmd` 启动。它会定位包内的 `runtime/python`、`python/seed47` 和 `models/Seed47_Model_Handoff`。
- 启动后直接进入 **土地覆盖精度评估**：选择分类图，补全自动生成的图例名称并检查配色，填写年份和 GEE 项目 ID，点击 **生成评估样点** 验证自动取数、抽样和自动打包。随后验证 **打开解译包**、**导入解译结果…**、**生成精度报告…**，再保存并重开工程。需要复现演示样例时，按桌面指南里的参数和预期结果核对。
- 工程、样点解译包和报告可以保存到单独的工作目录。模型权重按授权范围分发，验收数据及 GEE 凭证由使用者在本地保管。
