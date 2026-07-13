@echo off
setlocal
chcp 65001 > nul

set "ROOT_DIR=%~dp0"
set "QT_DIR=D:\Qt\6.6.3\msvc2019_64"
set "VCPKG_INSTALLED=%LOCALAPPDATA%\vcpkg\remote_sampling_validator\x64-windows-v145"
set "GDAL_DATA=%VCPKG_INSTALLED%\share\gdal"
set "PROJ_DATA=%VCPKG_INSTALLED%\share\proj"
set "PROJ_LIB=%PROJ_DATA%"
set "PATH=%QT_DIR%\bin;%VCPKG_INSTALLED%\bin;%PATH%"

call "D:\VS2026\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 goto fail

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
