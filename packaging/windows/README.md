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

## 部署和验收

- 复制整个发布目录到目标 Windows x64 机器，用 `Start-Seed47.cmd` 启动。它会定位包内的 `runtime/python`、`python/seed47` 和 `models/Seed47_Model_Handoff`。
- 在 **土地覆盖精度评估** 页选择匹配的两份 TIFF，依次验证 **生成评估样点**、**导出样点解译包…**、**导入解译结果…** 和 **生成精度报告…**，再保存并重开任务。需要复现演示样例时，按桌面指南里的参数和预期结果核对。
- 工程、样点解译包和报告可以保存到单独的工作目录。模型权重按授权范围分发，验收数据及 GEE 凭证由使用者在本地保管。
