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
if (-not (Test-Path $icon)) {
    try {
        Add-Type -AssemblyName System.Drawing
        $client = Get-ChildItem 'C:\Program Files\WindowsApps' -Directory |
            Where-Object { $_.Name -like '1F8B0F94.122165AE053F*' } |
            ForEach-Object { Get-ChildItem $_.FullName -Recurse -Filter cloudmusic.exe -ErrorAction SilentlyContinue } |
            Select-Object -First 1
        if ($client) {
            $extracted = [System.Drawing.Icon]::ExtractAssociatedIcon($client.FullName)
            $stream = [System.IO.File]::Create($icon)
            $extracted.Save($stream)
            $stream.Close()
        }
    } catch {
        Write-Warning "图标提取失败，快捷方式将使用默认图标：$($_.Exception.Message)"
    }
}

$desktop = [Environment]::GetFolderPath('Desktop')
$lnk = Join-Path $desktop "$Name.lnk"

$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut($lnk)
$shortcut.TargetPath = $exe
$shortcut.Arguments = '--bootstrap "' + $bootstrap + '"'
$shortcut.WorkingDirectory = $repo
if (Test-Path $icon) {
    $shortcut.IconLocation = "$icon,0"
}
$shortcut.Description = '启动网易云音乐并注入 BetterNCM'
$shortcut.WindowStyle = 1
$shortcut.Save()

Write-Host "已创建快捷方式：$lnk"
Write-Host "  目标: $exe"
Write-Host "  参数: --bootstrap `"$bootstrap`""
Write-Host "  日志: $env:TEMP\nextncm-launcher.log"
