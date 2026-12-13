# Seed 47 Windows x64 发布

使用 Qt 5.15.2、MSVC v142 构建 `Release|x64`。保留 VcpkgApplocalDeps，使 GDAL、PROJ 和依赖 DLL 随 Release EXE 输出。用预先安装了 `python/seed47/requirements-lock.txt` 的 Windows AMD64 Python 3.10.19 环境打包。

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

复制整个发布目录到目标 Windows x64 机器，双击 `Start-Seed47.cmd`。启动入口会定位同目录下的私有解释器、worker 和模型。打开 Seed 47 评估页，选择分类 TIFF 和同网格的 24 波段光谱 TIFF，填写参数并运行本地评估。工程、解译包和报告保存到自己的工作目录。

发布目录包含模型权重和 Python 依赖，请按模型授权范围分发。本地验收数据和 GEE 凭证由各自的工作环境保管。
