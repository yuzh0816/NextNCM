[CmdletBinding()]
param()

# Repeatable PowerShell vectors for the native tests in
# payload/tests/DataPathTests.cpp. This changes only this process's environment.
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'NextNCM.DataPath.psm1') -Force
$keys = 'NEXTNCM_PROFILE', 'BETTERNCM_PROFILE', 'LOCALAPPDATA', 'USERPROFILE',
    'NEXTNCM_TEST_ROOT', 'NEXTNCM_TEST_EMPTY'
$prior = @{}
foreach ($key in $keys) {
    $prior[$key] = [Environment]::GetEnvironmentVariable($key)
}

function Assert-Path([string]$actual, [string]$expected, [string]$name) {
    if ($actual -cne $expected) {
        throw "$name expected [$expected] but got [$actual]"
    }
    Write-Host "PASS $name"
}

try {
    $local = 'C:\test-user\AppData\Local'
    $userHome = 'C:\test-user'
    $env:LOCALAPPDATA = $local
    $env:USERPROFILE = $userHome
    $env:NEXTNCM_PROFILE = ''
    $env:BETTERNCM_PROFILE = ''
    Assert-Path (Resolve-NextNCMDataPath) "$local\NextNCM" 'default uses per-user NextNCM'

    $env:BETTERNCM_PROFILE = "$local\BetterNCM"
    Assert-Path (Resolve-NextNCMDataPath) "$local\NextNCM" 'legacy default upgrade uses NextNCM'
    $env:BETTERNCM_PROFILE = "$local\betterncm\"
    Assert-Path (Resolve-NextNCMDataPath) "$local\NextNCM" 'legacy comparison ignores case and slash'

    $env:BETTERNCM_PROFILE = 'C:\work\BetterNCM'
    Assert-Path (Resolve-NextNCMDataPath) 'C:\work\BetterNCM' 'custom legacy root remains supported'
    $env:NEXTNCM_PROFILE = 'D:\plugins-profile'
    Assert-Path (Resolve-NextNCMDataPath) 'D:\plugins-profile' 'NEXTNCM_PROFILE wins over every legacy value'

    $env:LOCALAPPDATA = ''
    $env:BETTERNCM_PROFILE = ''
    $env:NEXTNCM_PROFILE = ''
    Assert-Path (Resolve-NextNCMDataPath) "$userHome\NextNCM" 'user profile fallback is not a drive root'
    $env:USERPROFILE = ''
    Assert-Path (Resolve-NextNCMDataPath) 'C:\NextNCM' 'fully unset environment stays scoped to NextNCM'

    $env:LOCALAPPDATA = $local
    $env:USERPROFILE = $userHome
    $env:NEXTNCM_TEST_ROOT = $local
    $env:NEXTNCM_PROFILE = '%NEXTNCM_TEST_ROOT%\custom'
    Assert-Path (Resolve-NextNCMDataPath) "$local\custom" 'expand an explicit NextNCM profile'
    $env:NEXTNCM_PROFILE = ''
    $env:BETTERNCM_PROFILE = '%NEXTNCM_TEST_ROOT%\BetterNCM'
    Assert-Path (Resolve-NextNCMDataPath) "$local\NextNCM" 'expand a legacy default before choosing the root'

    $env:LOCALAPPDATA = 'test-relative'
    $env:BETTERNCM_PROFILE = 'test-relative\BetterNCM'
    Assert-Path (Resolve-NextNCMDataPath) 'test-relative\NextNCM' 'resolve a relative legacy default against the working directory'

    $env:LOCALAPPDATA = $local
    $env:BETTERNCM_PROFILE = ''
    $env:NEXTNCM_PROFILE = 'C:\'
    Assert-Path (Resolve-NextNCMDataPath) 'C:\' 'drive root is not trimmed'
} finally {
    foreach ($key in $keys) {
        if ($null -eq $prior[$key]) {
            Remove-Item "Env:$key" -ErrorAction SilentlyContinue
        } else {
            Set-Item "Env:$key" -Value $prior[$key]
        }
    }
}
Write-Host 'PowerShell data-root vectors passed.'
