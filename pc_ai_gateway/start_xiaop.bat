@echo off
setlocal
title XiaoP (P4-Jarvis) AI Gateway
cd /d "%~dp0"
set PYTHONUTF8=1
set "OLLAMA=%LOCALAPPDATA%\Programs\Ollama\ollama.exe"
if exist "%OLLAMA%" (
    tasklist /FI "IMAGENAME eq ollama.exe" 2>nul | find /I "ollama.exe" >nul
    if errorlevel 1 start "" /B "%OLLAMA%" serve >nul 2>&1
)
set "PYTHON=%LOCALAPPDATA%\Programs\Python\Python39\python.exe"
if not exist "%PYTHON%" set "PYTHON=python"
"%PYTHON%" -u server.py --open-ui
if errorlevel 1 (
    echo Gateway startup failed. See the error above.
    pause
    exit /b 1
)
