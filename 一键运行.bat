@echo off
setlocal EnableDelayedExpansion
chcp 65001 > nul

set "ROOT_DIR=%~dp0"
set "ROOT_DIR=%ROOT_DIR:~0,-1%"

call "D:\VS2026\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 goto fail

set "VCPKG_ROOT=D:\vcpkg"
set "VCPKG_INSTALLED=%VCPKG_ROOT%\installed\x64-windows"
set "QTDIR=D:\Qt\5.15.2\msvc2019_64"
set "GDAL_DATA=%VCPKG_INSTALLED%\share\gdal"
set "PROJ_DATA=%VCPKG_INSTALLED%\share\proj"
set "PROJ_LIB=%PROJ_DATA%"
set "PATH=%VCPKG_INSTALLED%\bin;%VCPKG_INSTALLED%\tools\gdal;%VCPKG_INSTALLED%\tools\proj;%QTDIR%\bin;%PATH%"

set "WORK_DRIVE="
for %%D in (R: S: T: U: V: W: X: Y: Z:) do (
    if not defined WORK_DRIVE (
        if not exist %%D\NUL set "WORK_DRIVE=%%D"
    )
)

if not defined WORK_DRIVE (
    echo No free drive letter is available.
    goto fail
)

subst %WORK_DRIVE% "%ROOT_DIR%"
if errorlevel 1 goto fail

pushd %WORK_DRIVE%\
if not exist build_qmake mkdir build_qmake
cd build_qmake

qmake ..\remote_sampling_validator.pro
if errorlevel 1 goto fail_mapped

nmake /f Makefile.Release
if errorlevel 1 goto fail_mapped

if not exist release\remote_sampling_validator.exe (
    echo Build finished but release\remote_sampling_validator.exe was not found.
    goto fail_mapped
)

echo Starting remote_sampling_validator...
release\remote_sampling_validator.exe

popd
subst %WORK_DRIVE% /d
endlocal
exit /b 0

:fail_mapped
popd
subst %WORK_DRIVE% /d

:fail
echo.
echo Failed. Press any key to close this window.
pause > nul
endlocal
exit /b 1
