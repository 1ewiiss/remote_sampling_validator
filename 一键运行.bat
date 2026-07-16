@echo off
setlocal
chcp 65001 > nul

set "ROOT_DIR=%~dp0"
set "QT_DIR=D:\Qt\5.15.2\msvc2019_64"
set "VCPKG_INSTALLED=%LOCALAPPDATA%\vcpkg\remote_sampling_validator\x64-windows-v142"
set "GDAL_DATA=%VCPKG_INSTALLED%\share\gdal"
set "PROJ_DATA=%VCPKG_INSTALLED%\share\proj"
set "PROJ_LIB=%PROJ_DATA%"
set "PATH=%QT_DIR%\bin;%VCPKG_INSTALLED%\debug\bin;%PATH%"

call "D:\VSBuildTools2022\VC\Auxiliary\Build\vcvarsall.bat" x64 -vcvars_ver=14.29
if errorlevel 1 goto fail

set "VCTargetsPath=D:\VSBuildTools2022\MSBuild\Microsoft\VC\v160\"

"D:\VS2026\MSBuild\Current\Bin\MSBuild.exe" "%ROOT_DIR%remote_sampling_validator.slnx" /p:Configuration=Debug /p:Platform=x64 /m
if errorlevel 1 goto fail

if not exist "%ROOT_DIR%x64\Debug\remote_sampling_validator.exe" (
    echo Debug build finished but x64\Debug\remote_sampling_validator.exe was not found.
    goto fail
)

echo Starting Debug build...
start "" "%ROOT_DIR%x64\Debug\remote_sampling_validator.exe"
endlocal
exit /b 0

:fail
echo.
echo Debug build or startup failed. Press any key to close this window.
pause > nul
endlocal
exit /b 1
