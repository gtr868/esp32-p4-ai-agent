# Create a Windows Desktop shortcut for XiaoP Native Desktop Client (小P智行中控.exe)
$ErrorActionPreference = "Stop"
$gwDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$exePath = Join-Path $gwDir "小P智行中控.exe"
$icoPath = Join-Path $gwDir "assets\xiaop_app.ico"
$desktop = [Environment]::GetFolderPath("Desktop")
$lnkPath = Join-Path $desktop "启动小P电脑AI网关.lnk"

if (-not (Test-Path $exePath)) {
    Write-Host "未找到 $exePath，请先运行 build_desktop_exe.bat 编译启动器。" -ForegroundColor Red
    exit 1
}

$ws = New-Object -ComObject WScript.Shell
$sc = $ws.CreateShortcut($lnkPath)
$sc.TargetPath = $exePath
$sc.WorkingDirectory = $gwDir
if (Test-Path $icoPath) { $sc.IconLocation = "$icoPath,0" }
$sc.Description = "小P 智行中控原生桌面软件 (ESP32-P4 AI Agent)"
$sc.Save()
Write-Host "已成功在桌面创建快捷方式: $lnkPath" -ForegroundColor Green
