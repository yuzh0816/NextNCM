# Installs the bundled BetterNCM-compatible plugins into NextNCM's data directory.
#
#   powershell -ExecutionPolicy Bypass -File tools\install-plugins.ps1
#
# bn-compat : shims window.betterncm_native over the payload HTTP API, relocates
#             the BetterNCM entry into the icon bar and rewrites the dead plugin
#             market mirrors to a reachable one. Required for the manager UI and
#             the plugin market to work with this injection chain.
# bn-probe  : diagnostics only; dumps DOM state into <datapath>\bnprobe.txt.
#
# Passing -Diagnostics also installs bn-probe.

param(
    [string]$DataPath,
    [switch]$Diagnostics
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$repo = Split-Path -Parent $PSScriptRoot
if (-not $DataPath) {
    Import-Module (Join-Path $PSScriptRoot 'NextNCM.DataPath.psm1') -Force
    $DataPath = Resolve-NextNCMDataPath
}
$pluginsDir = Join-Path $DataPath 'plugins'

if (-not (Test-Path $pluginsDir)) {
    New-Item -ItemType Directory -Path $pluginsDir -Force | Out-Null
}

# The payload silently skips every plugin whose slug is listed here, which is
# what kept the framework's registry empty before.
$disableList = Join-Path $DataPath 'disable_list.txt'
if (Test-Path $disableList) {
    $content = (Get-Content $disableList -Raw -ErrorAction SilentlyContinue)
    if ($content -and $content.Trim().Length -gt 0) {
        Write-Host "  clearing disable_list.txt (was: $($content.Trim()))"
        Set-Content -Path $disableList -Value '' -NoNewline -Encoding ASCII
    }
}

function Install-Plugin([string]$name) {
    $source = Join-Path $repo "plugins\$name"
    if (-not (Test-Path $source)) {
        throw "plugin source missing: $source"
    }
    # The payload names the extracted directory after this file, so it has to
    # match the manifest slug (otherwise a stale copy shows up as a duplicate
    # plugin in the manager).
    $slug = (Get-Content (Join-Path $source 'manifest.json') -Raw | ConvertFrom-Json).slug
    if (-not $slug) {
        throw "manifest.json of $name has no slug"
    }
    # Drop leftovers from earlier installs: the directory name (including the
    # hyphenated form used before) and any case variant of the slug.
    @($name, $slug) + @($slug.ToLowerInvariant()) | ForEach-Object {
        $candidate = $_
        $stale = Join-Path $pluginsDir "$candidate.plugin"
        if ((Test-Path $stale) -and
            ((Split-Path -Leaf $stale) -ine "$slug.plugin")) {
            Remove-Item $stale -Force
            Write-Host "  removed stale $candidate.plugin"
        }
    }
    $target = Join-Path $pluginsDir "$slug.plugin"
    if (Test-Path $target) {
        Remove-Item $target -Force
    }
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        (Resolve-Path $source).Path, $target,
        [System.IO.Compression.CompressionLevel]::Optimal, $false)
    Write-Host "  installed $slug.plugin"
}

Write-Host "Installing plugins into $pluginsDir"
Install-Plugin 'bn-compat'
if ($Diagnostics) {
    Install-Plugin 'bn-probe'
} else {
    Get-ChildItem $pluginsDir -Filter '*.plugin' | Where-Object {
        $_.BaseName -ieq 'BnProbe'
    } | ForEach-Object {
        Remove-Item $_.FullName -Force
        Write-Host "  removed $($_.Name) (use -Diagnostics to keep it)"
    }
}
Write-Host "Done. Restart NetEase Cloud Music through the NextNCM shortcut."
