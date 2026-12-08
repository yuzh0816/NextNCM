# Creates (or refreshes) a desktop shortcut that launches NetEase Cloud Music
# with the BetterNCM bootstrap preloaded, so a normal double click gives an
# already injected client.
#
#   pwsh -File tools\install-shortcut.ps1
#
# The shortcut runs the windowed build (nextncm-launcherw.exe): no console
# window, the launcher log goes to %TEMP%\nextncm-launcher.log.

param(
    [string]$Name = '网易云音乐 (BetterNCM)'
)

$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $repo 'build\launcher-test\nextncm-launcherw.exe'
$bootstrap = Join-Path $repo 'build\test-payload\BnBootstrap.dll'
$icon = Join-Path $repo 'build\launcher-test\ncm.ico'

if (-not (Test-Path $exe)) {
    throw "找不到 $exe，先运行 build\launcher-test\build.bat"
}
if (-not (Test-Path $bootstrap)) {
    throw "找不到 $bootstrap，先运行 build\launcher-test\build-bootstrap.bat"
}

# Grab the client icon when it is not there yet (best effort: the MSIX package
# directory is readable, so the icon of cloudmusic.exe can be extracted).
#
# Note: ExtractAssociatedIcon only ever produces a single 32x32 frame, and an
# Explorer view at 48/256 px upscales that into a blurry icon. scripts/make-icon.py
# builds a proper 16..256 .ico from the package's 1240 px logo instead, and the
# launcher exe embeds it (src/launcher/launcher.rc), so the shortcut normally just
# points at the exe and never needs a loose .ico at all.
if (-not (Test-Path $icon)) {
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

$desktop = [Environment]::GetFolderPath('Desktop')
$lnk = Join-Path $desktop "$Name.lnk"

$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($lnk)
$shortcut.TargetPath = $exe
$shortcut.Arguments = '--bootstrap "' + $bootstrap + '"'
$shortcut.WorkingDirectory = $repo
# Prefer the generated .ico (16..256 frames); the exe carries the same icon, so
# either way Explorer has real pixels for a 48 px desktop and a 256 px view.
$shortcut.IconLocation = if (Test-Path $icon) { "$icon,0" } else { "$exe,0" }
$shortcut.Description = '启动网易云音乐并注入 BetterNCM'
$shortcut.WindowStyle = 1
$shortcut.Save()

Write-Host "已创建快捷方式：$lnk"
Write-Host "  目标: $exe"
Write-Host "  参数: --bootstrap `"$bootstrap`""
Write-Host "  日志: $env:TEMP\nextncm-launcher.log"
