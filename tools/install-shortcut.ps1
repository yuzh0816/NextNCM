# Creates (or refreshes) a desktop shortcut that launches NetEase Cloud Music
# with the NextNCM bootstrap preloaded, so a normal double click gives an
# already injected client.
#
#   pwsh -File tools\install-shortcut.ps1
#
# The shortcut runs a small wscript trampoline, which starts the windowed
# launcher through CreateProcess instead of ShellExecute. This keeps the
# launcher console-free while avoiding the per-file SmartScreen warning that
# Windows shows for every freshly rebuilt, unsigned launcher hash.

param(
    [string]$Name = '网易云音乐 (NextNCM)'
)

$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $repo 'build\launcher-test\nextncm-launcherw.exe'
$bootstrap = Join-Path $repo 'build\test-payload\BnBootstrap.dll'
$iconSource = Join-Path $repo 'src\launcher\ncm.ico'
$iconDir = Join-Path $env:LOCALAPPDATA 'NextNCM'
$icon = Join-Path $iconDir 'nextncm.ico'
$vbsSource = Join-Path $repo 'tools\nextncm-launch.vbs'
$vbs = Join-Path $repo 'build\launcher-test\NextNCM.vbs'
$wscript = Join-Path $env:WINDIR 'System32\wscript.exe'

if (-not (Test-Path $exe)) {
    throw "找不到 $exe，先运行 build\launcher-test\build.bat"
}
if (-not (Test-Path $bootstrap)) {
    throw "找不到 $bootstrap，先运行 build\launcher-test\build-bootstrap.bat"
}
if (-not (Test-Path $vbsSource)) {
    throw "找不到 $vbsSource"
}
Copy-Item -LiteralPath $vbsSource -Destination $vbs -Force

# The shortcut icon must live outside the repo. Explorer's icon extractor can
# fail to read .ico files under the sandboxed build tree, which leaves a blank
# page icon on the desktop; a copy under %LOCALAPPDATA%\NextNCM renders fine.
# scripts/make-icon.py builds the tracked 16..256 source ico; the launcher exe
# embeds the same image.
if (-not (Test-Path $iconSource)) {
    $generator = Join-Path $repo 'scripts\make-icon.py'
    $python = (Get-Command python -ErrorAction SilentlyContinue)
    if ((Test-Path $generator) -and $python) {
        try {
            & $python.Source $generator | Out-Host
        } catch {
            Write-Warning "图标生成失败：$($_.Exception.Message)"
        }
    }
}
if (-not (Test-Path $iconSource)) {
    throw "找不到 $iconSource"
}
New-Item -ItemType Directory -Force -Path $iconDir | Out-Null
Copy-Item -LiteralPath $iconSource -Destination $icon -Force

$desktop = [Environment]::GetFolderPath('Desktop')
$lnk = Join-Path $desktop "$Name.lnk"

$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($lnk)
$shortcut.TargetPath = $wscript
$shortcut.Arguments = '"' + $vbs + '"'
$shortcut.WorkingDirectory = $repo
# Prefer the generated .ico (16..256 frames); the exe carries the same icon, so
# either way Explorer has real pixels for a 48 px desktop and a 256 px view.
$shortcut.IconLocation = "$icon,0"
$shortcut.Description = '启动网易云音乐并注入 NextNCM'
$shortcut.WindowStyle = 1
$shortcut.Save()

Write-Host "已创建快捷方式：$lnk"
Write-Host "  目标: $wscript"
Write-Host "  参数: `"$vbs`""
Write-Host "  启动器: $exe"
Write-Host "  日志: $env:TEMP\nextncm-launcher.log"
