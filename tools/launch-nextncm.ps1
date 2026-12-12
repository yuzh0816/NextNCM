# NextNCM desktop launcher.
#
# The desktop shortcut runs:
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden
#                  -File <repo>\tools\launch-nextncm.ps1
#
# What it does:
#   1. arm a watcher that polls for a new cloudmusic.exe and injects
#      BnBootstrap.dll with CreateRemoteThread(LoadLibraryW) before CEF calls
#      cef_execute_process;
#   2. activate the Store app (IApplicationActivationManager, then
#      shell:AppsFolder, explorer, and finally the packaged exe).
#
# Speed notes:
#   * the injector is precompiled to build\injector\NextNcmInject.dll, so a
#     normal start only loads the assembly (~50 ms) instead of compiling C#
#     with Add-Type (~2.5 s under Windows PowerShell 5.1);
#   * the watcher runs on a background thread of the same process, so no
#     second powershell.exe has to boot;
#   * the watcher is armed before activation, so the click-to-launch delay is
#     only the interpreter start-up.
#
# Usage:
#   powershell -File tools\launch-nextncm.ps1           # normal launch
#   powershell -File tools\launch-nextncm.ps1 -Status   # report only
#
# Log: %TEMP%\nextncm-launch.log

param(
    [switch]$Status
)

$ErrorActionPreference = 'Continue'

$repo      = Split-Path -Parent $PSScriptRoot
$payload   = Join-Path $repo 'build\next-payload'
$bootstrap = Join-Path $payload 'BnBootstrap.dll'
$aumid     = '1F8B0F94.122165AE053F_j2p0p5q0044a6!CLOUDMUSIC'
$log       = Join-Path $env:TEMP 'nextncm-launch.log'
$csSource  = Join-Path $PSScriptRoot 'NextNcmInject.cs'
$csDll     = Join-Path $repo 'build\injector\NextNcmInject.dll'

function Write-Log([string]$message) {
    try {
        $stamp = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss.fff')
        Add-Content -LiteralPath $log -Encoding UTF8 -Value ('[' + $stamp + '] ' + $message)
    } catch { }
}

function Initialize-Injector {
    $needBuild = $true
    if ((Test-Path -LiteralPath $csDll) -and (Test-Path -LiteralPath $csSource)) {
        try {
            $dllTime = (Get-Item -LiteralPath $csDll).LastWriteTimeUtc
            $srcTime = (Get-Item -LiteralPath $csSource).LastWriteTimeUtc
            if ($dllTime -ge $srcTime) { $needBuild = $false }
        } catch { }
    }

    if ($needBuild) {
        $dir = Split-Path -Parent $csDll
        if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
        try {
            Add-Type -Path $csSource -OutputAssembly $csDll -OutputType Library -ErrorAction Stop
        } catch {
            Write-Log "injector: compile failed: $($_.Exception.Message)"
            return $false
        }
    }

    try {
        # Load from bytes: a plain Add-Type -Path is refused with 0x80131515
        # when the dll is in a blocked zone (mark-of-the-web).
        $bytes = [System.IO.File]::ReadAllBytes($csDll)
        [void][System.Reflection.Assembly]::Load($bytes)
        return $true
    } catch {
        Write-Log "injector: load failed: $($_.Exception.Message)"
        return $false
    }
}

function Wait-ClientExit([int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        if (@(Get-Process cloudmusic -ErrorAction SilentlyContinue).Count -eq 0) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

function Start-Client {
    # Try every activation route; the watcher is already waiting, so the client
    # is injected the moment its process shows up.

    $hr = 0
    $activated = [NextNcm.Native]::Activate($aumid, [ref]$hr)
    Write-Log ("activate: hr=0x{0:X8} pid={1}" -f $hr, $activated)
    if ($activated -gt 0) { return $true }

    try {
        Start-Process -FilePath ('shell:AppsFolder\' + $aumid) -ErrorAction Stop
        Write-Log 'activate: shell:AppsFolder requested'
        return $true
    } catch {
        Write-Log "activate: shell:AppsFolder failed: $($_.Exception.Message)"
    }

    try {
        Start-Process -FilePath 'explorer.exe' -ArgumentList ('shell:AppsFolder\' + $aumid) -ErrorAction Stop
        Write-Log 'activate: explorer.exe shell:AppsFolder requested'
        return $true
    } catch {
        Write-Log "activate: explorer failed: $($_.Exception.Message)"
    }

    try {
        $appsRoot = Join-Path $env:ProgramFiles 'WindowsApps'
        $pkg = Get-ChildItem -LiteralPath $appsRoot -Directory -Filter '1F8B0F94.122165AE053F_*_x64__j2p0p5q0044a6' -ErrorAction Stop | Sort-Object Name -Descending | Select-Object -First 1
        if ($pkg) {
            $clientExe = Join-Path $pkg.FullName 'VFS\ProgramFilesX86\Netease\CloudMusic\cloudmusic.exe'
            if (Test-Path -LiteralPath $clientExe) {
                Start-Process -FilePath $clientExe -WorkingDirectory (Split-Path -Parent $clientExe) -ErrorAction Stop
                Write-Log "activate: direct exe $clientExe"
                return $true
            }
        }
        Write-Log 'activate: direct exe not found'
    } catch {
        Write-Log "activate: direct exe failed: $($_.Exception.Message)"
    }
    return $false
}

# ---------------------------------------------------------------------------

if (-not (Initialize-Injector)) { exit 2 }
[NextNcm.Native]::LogPath = $log

if ($Status) {
    $pids = [NextNcm.Native]::ClientPids()
    if ($pids.Count -eq 0) { 'not running'; exit 1 }
    foreach ($p in $pids) { "pid $p injected=$([NextNcm.Native]::IsInjected($p))" }
    exit 0
}

if (-not (Test-Path -LiteralPath $bootstrap)) {
    Write-Log "launch: missing bootstrap $bootstrap"
    exit 3
}

Write-Log 'launch: begin'

# Already running with NextNCM loaded: just bring it forward.
$existing = [NextNcm.Native]::ClientPids()
$injectedPids = @($existing | Where-Object { [NextNcm.Native]::IsInjected($_) })
if ($injectedPids.Count -gt 0) {
    Write-Log ('launch: already injected pid ' + ($injectedPids -join ','))
    [NextNcm.Native]::FocusProcess($injectedPids[0]) | Out-Null
    exit 0
}

# A plain client is running: it would swallow the single-instance activation
# and the bootstrap could no longer hook CEF, so restart it.
if ($existing.Count -gt 0) {
    Write-Log ('launch: stopping un-injected client pid ' + ($existing -join ','))
    $existing | ForEach-Object { Stop-Process -Id $_ -Force -ErrorAction SilentlyContinue }
    Wait-ClientExit 8 | Out-Null
    Start-Sleep -Milliseconds 120
}

[NextNcm.Native]::SnapshotBaseline()
[NextNcm.Native]::WatchStart($bootstrap, 25000)

$clientStarted = Start-Client

$deadline = (Get-Date).AddSeconds(22)
while ([NextNcm.Native]::ResultPid -le 0 -and -not [NextNcm.Native]::Finished -and (Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 50
}

$injectedPid = [NextNcm.Native]::ResultPid
if ($injectedPid -gt 0) {
    Write-Log "launch: injected into pid $injectedPid"
} else {
    Write-Log 'launch: no injection happened'
}

if (-not $clientStarted -and @([NextNcm.Native]::ClientPids()).Count -eq 0) {
    try {
        Add-Type -AssemblyName System.Windows.Forms -ErrorAction Stop
        $text = 'NetEase Cloud Music did not start.' + "`r`n`r`n" + 'Log: ' + $log
        [System.Windows.Forms.MessageBox]::Show($text, 'NextNCM', [System.Windows.Forms.MessageBoxButtons]::OK, [System.Windows.Forms.MessageBoxIcon]::Warning) | Out-Null
    } catch { }
}

# Wait for the window and bring it forward.
for ($i = 0; $i -lt 30; $i++) {
    if ($injectedPid -gt 0 -and [NextNcm.Native]::FocusProcess($injectedPid)) { break }
    Start-Sleep -Milliseconds 200
}

Write-Log 'launch: done'
