# Creates (or refreshes) the desktop shortcut that starts NetEase Cloud Music
# with the NextNCM payload already injected.
#
#   powershell -File tools\install-shortcut.ps1
#
# The shortcut targets wscript.exe with tools\launch-nextncm.vbs, which starts
# tools\launch-nextncm.ps1 through a hidden window. wscript is a GUI-subsystem
# host, so nothing flashes - a shortcut that targets powershell.exe directly
# still shows its console for a moment while the interpreter starts.
# The PowerShell script arms a watcher and then activates the Store app, so the
# bootstrap DLL lands in cloudmusic.exe before CEF starts.
#
# Icon: %LOCALAPPDATA%\NextNCM\nextncm.ico (16..256 px frames, produced by
# scripts\make-icon.py) when present, otherwise the .ico next to the launcher.

param(
    [string]$Name = '网易云音乐 (NextNCM)'
)

$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
$launcher = Join-Path $repo 'tools\launch-nextncm.ps1'
$wrapper = Join-Path $repo 'tools\launch-nextncm.vbs'
$payload = Join-Path $repo 'build\next-payload'

if (-not (Test-Path -LiteralPath $launcher)) {
    throw "找不到 $launcher"
}
if (-not (Test-Path -LiteralPath $wrapper)) {
    throw "找不到 $wrapper"
}
if (-not (Test-Path -LiteralPath (Join-Path $payload 'BnBootstrap.dll'))) {
    throw "找不到 build\next-payload\BnBootstrap.dll"
}

$iconCandidates = @(
    (Join-Path $env:LOCALAPPDATA 'NextNCM\nextncm.ico'),
    (Join-Path $repo 'build\launcher-test\ncm.ico')
)
$icon = $iconCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $icon) { $icon = Join-Path $payload 'BetterNCMII.dll' }

$desktop = [Environment]::GetFolderPath('Desktop')
$lnk = Join-Path $desktop "$Name.lnk"

$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($lnk)
$shortcut.TargetPath = Join-Path $env:SystemRoot 'System32\wscript.exe'
$shortcut.Arguments = '"' + $wrapper + '"'
$shortcut.WorkingDirectory = $repo
$shortcut.IconLocation = "$icon,0"
$shortcut.Description = '启动网易云音乐并注入 NextNCM'
$shortcut.WindowStyle = 1
$shortcut.Save()

Write-Host "已创建快捷方式：$lnk"
Write-Host "  目标: wscript.exe"
Write-Host "  参数: $($shortcut.Arguments)"
Write-Host "  图标: $icon,0"
Write-Host "  日志: $env:TEMP\nextncm-launch.log"
