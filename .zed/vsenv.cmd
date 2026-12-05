@echo off

setlocal

if defined VSINSTALLDIR goto llvm

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vs
set "VSINSTALL="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL goto no_vs

set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
set "START_DIR=%CD%"
call "%VSINSTALL%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 -no_logo
cd /d "%START_DIR%"
if not defined VSINSTALLDIR goto no_vs

:llvm
if exist "%VSINSTALLDIR%VC\Tools\Llvm\x64\bin\clang-cl.exe" set "PATH=%VSINSTALLDIR%VC\Tools\Llvm\x64\bin;%PATH%"
if not defined VCPKG_ROOT set "VCPKG_ROOT=%VSINSTALLDIR%VC\vcpkg"

%*
exit /b %ERRORLEVEL%

:no_vs
echo error: no Visual Studio installation with the C++ x64 tools found. 1>&2
exit /b 1
