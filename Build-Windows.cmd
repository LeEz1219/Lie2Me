@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" || exit /b 1
set "log=%CD%\windows-build.log"
echo Lie2Me Windows x64 build >"%log%"
if not defined VCPKG_ROOT if exist "%CD%\..\vcpkg\vcpkg.exe" for %%i in ("%CD%\..\vcpkg") do set "VCPKG_ROOT=%%~fi"
if not defined VCPKG_ROOT if exist "C:\src\vcpkg\vcpkg.exe" set "VCPKG_ROOT=C:\src\vcpkg"
if not defined VCPKG_ROOT if exist "C:\vcpkg\vcpkg.exe" set "VCPKG_ROOT=C:\vcpkg"
set "saved_vcpkg=%VCPKG_ROOT%"
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto python
set "locator=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%locator%" goto python
set "vsdir="
for /f "delims=" %%i in ('"%locator%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath') do set "vsdir=%%i"
if defined vsdir call "%vsdir%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64 >>"%log%" 2>&1

:python
cd /d "%~dp0"
if defined saved_vcpkg set "VCPKG_ROOT=%saved_vcpkg%"
set "pycmd=py -3"
%pycmd% -c "import sys; sys.exit(sys.version_info < (3,10) or sys.maxsize <= 2**32)" >nul 2>&1
if not errorlevel 1 goto build
set "pycmd=python"
%pycmd% -c "import sys; sys.exit(sys.version_info < (3,10) or sys.maxsize <= 2**32)" >nul 2>&1
if not errorlevel 1 goto build
echo Install x64 Python 3.10 or later from https://www.python.org/downloads/windows/ and reopen this launcher.
echo Missing x64 Python 3.10 or later. >>"%log%"
set "result=1"
goto done

:build
%pycmd% -u packaging\build-windows.py %*
set "result=%errorlevel%"
:done
echo Log: "%log%"
popd
if "%~1"=="" pause
exit /b %result%
