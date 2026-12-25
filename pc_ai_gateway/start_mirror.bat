@echo off
chcp 65001 >nul
cd /d "%~dp0"
set "BOARD_IP=%~1"
if "%BOARD_IP%"=="" set "BOARD_IP=192.168.1.100"
echo Starting P4-Jarvis 10.1-inch Screen Mirror Viewer (%BOARD_IP%)...
python p4_mirror.py --ip %BOARD_IP%
pause
