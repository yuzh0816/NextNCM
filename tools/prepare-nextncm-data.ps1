[CmdletBinding()]
param(
    # Dry-run by default. Apply only with the client fully stopped.
    [switch]$Apply,
    [switch]$InstallPlugins
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Import-Module (Join-Path $PSScriptRoot 'NextNCM.DataPath.psm1') -Force
function Assert-ClientStopped {
    $active = @(Get-Process cloudmusic,nextncm-launcher,nextncm-launcherw -ErrorAction SilentlyContinue)
    if ($active.Count) {
        throw "The client/launcher is still running; stop it before changing NextNCM data/plugins: $($active.Id -join ',')"
    }
}
$selected = Resolve-NextNCMDataPath
$local = $env:LOCALAPPDATA
if (! $local) { throw 'LOCALAPPDATA is required for the legacy default migration' }
$defaultNext = Join-Path $local 'NextNCM'
# An intentionally custom profile remains a separate data location. Do not
# rename or copy that directory as if it were the default installer folder.
if (![string]::Equals($selected.TrimEnd('\', '/'), $defaultNext.TrimEnd('\', '/'), [StringComparison]::OrdinalIgnoreCase)) {
    if ($Apply -and $InstallPlugins) {
        Assert-ClientStopped
        & (Join-Path $PSScriptRoot 'install-plugins.ps1') -DataPath $selected
        if (!(Test-Path (Join-Path $selected 'plugins\BnCompat.plugin') -PathType Leaf)) {
            throw "The requested custom-profile plugin installation was not completed: $selected"
        }
    }
    [pscustomobject]@{ DataRoot = $selected; Action = 'preserve-custom-profile'; OldRoot = $null }
    return
}

$pairs = @(@{
    Kind = 'local'
    Old = Join-Path $local 'BetterNCM'
    New = $defaultNext
})
$packageBase = Join-Path (Join-Path $local 'Packages') '1F8B0F94.122165AE053F_j2p0p5q0044a6\LocalCache\Local'
# Never manufacture a directory for another package if this exact MSIX family is absent.
if (Test-Path $packageBase -PathType Container) {
    $pairs += @{
        Kind = 'MSIX-redirected'
        Old = Join-Path $packageBase 'BetterNCM'
        New = Join-Path $packageBase 'NextNCM'
    }
}

$reports = foreach ($pair in $pairs) {
    $oldExists = Test-Path $pair.Old -PathType Container
    $newExists = Test-Path $pair.New -PathType Container
    if ((Test-Path $pair.Old -PathType Leaf) -or (Test-Path $pair.New -PathType Leaf)) {
        throw "Data path is unexpectedly a file: $($pair.Kind)"
    }
    $newEmpty = $false
    if ($oldExists) {
        $oldItem = Get-Item $pair.Old -Force
        if ($oldItem.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Reparse-point migration is not automatic: $($pair.Old)"
        }
    }
    if ($newExists) {
        $newItem = Get-Item $pair.New -Force
        if ($newItem.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Reparse-point target is not automatic: $($pair.New)"
        }
        $newEmpty = (@(Get-ChildItem $pair.New -Force).Count -eq 0)
        if ($oldExists -and ! $newEmpty) {
            throw "Both real/populated data roots exist; refusing a lossy merge: $($pair.Old) / $($pair.New)"
        }
    }
    [pscustomobject]@{
        Kind = $pair.Kind
        OldRoot = if ($oldExists) { $pair.Old } else { $null }
        DataRoot = $pair.New
        Action = if ($oldExists) { 'rename-legacy-default' } elseif ($newExists) { 'keep-existing' } else { 'create-data-root' }
        EmptyTargetToRemove = $oldExists -and $newExists
        SelectedCustomProfile = $null
    }
}

if (! $Apply) {
    $reports
    Write-Host 'Dry run: no files were changed. Use -Apply after the client has exited.'
    return
}
Assert-ClientStopped

$journal = Join-Path $repo 'build\nextncm-data-migration.jsonl'
$journalDirectory = Split-Path -Parent $journal
$utf8 = New-Object System.Text.UTF8Encoding($false)
New-Item -ItemType Directory -Force -Path $journalDirectory | Out-Null
foreach ($report in $reports) {
    if ($report.EmptyTargetToRemove) {
        $target = [IO.Path]::GetFullPath($report.DataRoot)
        if ([IO.Path]::GetFileName($target) -ine 'NextNCM' -or
            [string]::Equals($target, [IO.Path]::GetPathRoot($target), [StringComparison]::OrdinalIgnoreCase)) {
            throw "Refusing to remove an unexpected directory: $target"
        }
        # Recheck that this is the expected, completely empty directory. No
        # recursive remove: any newly appearing file aborts this command.
        if (@(Get-ChildItem $target -Force).Count) { throw "Target became non-empty: $target" }
        Remove-Item -LiteralPath $target -Force
    }
    if ($report.Action -eq 'create-data-root') {
        New-Item -ItemType Directory -Path $report.DataRoot -Force | Out-Null
    } elseif ($report.Action -eq 'rename-legacy-default') {
        Move-Item -LiteralPath $report.OldRoot -Destination $report.DataRoot
        if (Test-Path $report.OldRoot) { throw "Legacy directory still exists: $($report.OldRoot)" }
    }
    if (! (Test-Path $report.DataRoot -PathType Container)) {
        throw "Expected data root is missing after migration: $($report.DataRoot)"
    }
    $entry = [ordered]@{
        at = [DateTimeOffset]::Now.ToString('o')
        kind = $report.Kind
        old = $report.OldRoot
        new = $report.DataRoot
        action = $report.Action
    } | ConvertTo-Json -Compress
    [IO.File]::AppendAllText($journal, $entry + "`n", $utf8)
}

if ($InstallPlugins) {
    & (Join-Path $PSScriptRoot 'install-plugins.ps1') -DataPath $selected
}
Write-Host "NextNCM data migration complete: $selected"
$reports
