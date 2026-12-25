# `remote_sampling_validator` vcpkg Manifest 迁移交接说明

> 这份文档记录早期 vcpkg Manifest 迁移时的配置和验收结果。v1.0.1 已关闭构建时自动安装，实际构建请按 [Windows x64 构建与发布](../../packaging/windows/README.md) 准备依赖。当前基线及端口选项见 [vcpkg.json](../../vcpkg.json)。

> 编写日期：2026-07-11  
> 迁移时分支：`chore/vcpkg-manifest`\
> 开发环境：Visual Studio 2026、Qt 5.15.2、C++17、MSVC v142、x64

## 1. 修改原因

项目加入 GDAL 和 PROJ 后，原工程文件中写死了本机的 vcpkg 路径，并手动配置头文件、库目录和 `gdal.lib`、`proj.lib`。这会导致其他同学在不同路径安装 vcpkg 后出现以下问题：

- 找不到 `gdal_priv.h`、`ogr_spatialref.h` 等头文件；
- Debug/Release 库选择不正确；
- 找不到 GDAL、PROJ 或它们依赖的 DLL；
- 每台电脑都要手动修改 `.vcxproj`。

现在已迁移为 **vcpkg Manifest 模式**。依赖版本和 triplet 随仓库保存，每位同学可以把 vcpkg 安装在任意路径；完成一次本机集成后，Visual Studio 会在构建时自动还原依赖。

## 2. 仓库中的修改

### 2.1 新增 `vcpkg.json`

用于声明项目依赖和固定 vcpkg 基线：

```json
{
  "builtin-baseline": "97b19caab97ab0c8d36c93230046c8c45fcd41d0",
  "dependencies": [
    "gdal",
    "proj"
  ]
}
```

以后需要增加第三方库时，应优先在这里增加依赖，不要在 `.vcxproj` 中写死个人电脑上的库路径。

### 2.2 新增 `vcpkg-configuration.json`

用于让 vcpkg 找到项目自带的自定义 triplet：

```json
{
  "overlay-triplets": [
    "triplets"
  ]
}
```

### 2.3 新增 `triplets/x64-windows-v142.cmake`

用于明确要求依赖库采用 x64、动态链接和 MSVC v142 编译：

```cmake
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_PLATFORM_TOOLSET v142)
```

因此，同学 B 的 Visual Studio 中也必须安装 **“MSVC v142 - VS 2019 C++ x64/x86 生成工具”**。

### 2.4 修改 `remote_sampling_validator.vcxproj`

工程文件中加入以下配置：

```xml
<PropertyGroup Label="Vcpkg">
  <VcpkgEnabled>true</VcpkgEnabled>
  <VcpkgEnableManifest>true</VcpkgEnableManifest>
  <VcpkgManifestInstall>true</VcpkgManifestInstall>
  <VcpkgManifestRoot>$(MSBuildProjectDirectory)\</VcpkgManifestRoot>
  <VcpkgTriplet>x64-windows-v142</VcpkgTriplet>
  <VcpkgHostTriplet>x64-windows</VcpkgHostTriplet>
  <VcpkgApplocalDeps>true</VcpkgApplocalDeps>
</PropertyGroup>
```

同时删除了原来以下类型的手动配置：

- 写死的 vcpkg 根目录；
- 写死的 `installed/.../include` 头文件目录；
- 写死的 `installed/.../lib` 库目录；
- 手动填写的 `gdal.lib` 和 `proj.lib`。

Manifest 集成会自动完成这些工作，并根据构建类型选择正确的库：

- Debug：`gdald.lib`、`proj_d.lib`；
- Release：`gdal.lib`、`proj.lib`。

`VcpkgApplocalDeps` 还会把运行所需 DLL 复制到程序输出目录。

### 2.5 修改 `.gitignore`

新增：

```gitignore
# vcpkg manifest dependencies
vcpkg_installed/
```

`vcpkg_installed` 是每台电脑自动生成的依赖目录，体积较大，不能提交到 GitHub。

## 3. 同学 B 首次使用前的本机配置

### 3.1 确认 Visual Studio 组件

打开 Visual Studio Installer，确认已安装：

- 使用 C++ 的桌面开发；
- MSVC v142 - VS 2019 C++ x64/x86 生成工具；
- Windows SDK；
- Qt 5.15.2 对应的 `msvc2019_64` 套件。

### 3.2 安装 vcpkg

vcpkg 可以安装在任意目录，不要求和同学 A 相同。以下以 `D:\tools\vcpkg` 为例，在 Git Bash 中执行：

```bash
git clone https://github.com/microsoft/vcpkg.git /d/tools/vcpkg
cd /d/tools/vcpkg
cmd.exe /c bootstrap-vcpkg.bat
./vcpkg.exe integrate install
```

如果已经安装 vcpkg，不必重新克隆，只需进入现有目录并执行：

```bash
./vcpkg.exe integrate install
```

执行成功后，关闭并重新打开 Visual Studio。每台电脑只需做一次集成；vcpkg 的实际安装路径不应写进仓库。

同学 A 当前的本机 vcpkg 路径是 `D:\project\c\vcpkg`，这只是个人环境信息，不是项目要求。

## 4. 同学 B 拉取并构建

如果该修改还在分支中：

```bash
cd /d/project/c/remote_sampling_validator
git fetch origin
git switch chore/vcpkg-manifest
git pull --ff-only origin chore/vcpkg-manifest
```

如果该分支已经合并到主分支，则切换到团队实际使用的主分支后拉取即可，例如：

```bash
git switch main
git pull --ff-only origin main
```

然后：

1. 用 Visual Studio 打开解决方案；
2. 选择 `Debug` 和 `x64`；
3. 执行“生成 → 重新生成解决方案”；
4. 首次生成会自动下载并编译 GDAL、PROJ 及其传递依赖，所需时间较长；
5. 等待输出窗口出现“生成成功”后再运行程序。

自动还原的依赖位于项目目录下：

```text
vcpkg_installed/x64-windows-v142/
```

该目录可以删除后重新生成，但不要提交。

## 5. 已验证结果

当前环境已经完成以下验证：

- Manifest 自动安装 GDAL 和 PROJ 成功；
- v142 自定义 triplet 生效；
- Debug x64 编译、链接成功；
- GDAL、PROJ 及传递依赖 DLL 已自动部署；
- 已生成 `x64\Debug\remote_sampling_validator.exe`；
- 程序已经能够正常打开。

本次验证中安装到项目的主要版本为：

- GDAL：`3.12.4#2`；
- PROJ：`9.8.1`。

具体依赖版本由 `vcpkg.json` 中的 `builtin-baseline` 和 vcpkg port 共同确定。

## 6. Git 提交范围

应提交：

```text
.gitignore
remote_sampling_validator.vcxproj
vcpkg.json
vcpkg-configuration.json
triplets/x64-windows-v142.cmake
```

不应提交：

```text
vcpkg_installed/
x64/
.vs/
*.user
```

建议提交命令：

```bash
git add .gitignore remote_sampling_validator.vcxproj vcpkg.json vcpkg-configuration.json triplets/x64-windows-v142.cmake
git commit -m "chore(build): migrate dependencies to vcpkg manifest"
git push -u origin chore/vcpkg-manifest
```

提交前先执行 `git status` 和 `git diff --cached`，确认没有包含个人配置、构建产物或无关修改。

## 7. 常见问题

### 构建时没有自动安装依赖

依次检查：

1. `vcpkg.exe integrate install` 是否执行成功；
2. 是否重新启动了 Visual Studio；
3. 项目根目录是否同时存在 `vcpkg.json` 和 `vcpkg-configuration.json`；
4. 当前平台是否为 `x64`；
5. Visual Studio 是否安装了 v142 工具集。

### 仍然提示找不到 GDAL/PROJ 头文件

不要重新手动填写包含目录。先执行：

1. 关闭 Visual Studio；
2. 删除项目中的 `vcpkg_installed` 目录；
3. 重新打开解决方案；
4. 重新生成项目，让 Manifest 重新还原依赖。

### 程序运行时提示缺少 DLL

正常情况下 `VcpkgApplocalDeps` 会自动复制 DLL。若仍出现问题，先确认是从 Visual Studio 当前构建生成的 `x64\Debug` 或 `x64\Release` 目录运行，而不是旧的可执行文件，然后重新生成解决方案。

### GDAL/PROJ 运行时找不到数据文件

如果以后实际执行坐标转换或栅格数据操作时提示找不到 GDAL/PROJ 数据，可以在项目调试环境中加入：

```text
GDAL_DATA=$(ProjectDir)vcpkg_installed\x64-windows-v142\share\gdal
PROJ_DATA=$(ProjectDir)vcpkg_installed\x64-windows-v142\share\proj
```

当前主窗口已能正常打开，因此这不是现阶段必须添加的配置；出现相关运行时错误时再检查。

## 8. 额外注意事项

仓库中的 `.pro` 文件仍属于原来的 qmake 配置。当前已经验证的是 Visual Studio 使用的 `.vcxproj`。如果团队以后改为通过 `.pro`/qmake 构建，需要单独同步 qmake 下的 GDAL、PROJ 依赖配置，不能直接假定 Manifest 设置会自动应用到 `.pro`。
