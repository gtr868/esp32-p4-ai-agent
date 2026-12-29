@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

set "CSC=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
if not exist "%CSC%" set "CSC=%WINDIR%\Microsoft.NET\Framework\v4.0.30319\csc.exe"
if not exist "%CSC%" (
    echo [ERROR] Could not find .NET Framework csc.exe on this Windows machine.
    pause
    exit /b 1
)

echo Building XiaoP Native Windows Launcher (小P智行中控.exe)...
"%CSC%" /nologo /target:winexe /optimize+ /win32icon:assets\xiaop_app.ico /out:"小P智行中控.exe" /reference:System.Windows.Forms.dll desktop_launcher.cs
if errorlevel 1 (
    echo [ERROR] Build failed!
    pause
    exit /b 1
)
echo [OK] Built 小P智行中控.exe successfully!
pause
