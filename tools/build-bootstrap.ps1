[CmdletBinding()]
param(
    [string]$OutputDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\next-payload')
)

# Build the CEF bootstrap beside the newly compiled payload, not in the
# directory whose DLLs the existing desktop shortcut currently loads.
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$source = Join-Path $repo 'src\launcher\bootstrap\bn_bootstrap.cc'
$out = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $out -Force | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -requires 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64' -property installationPath
if (! $vsRoot) {
    $vsCandidates = @(
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\Community'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\Professional'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\Enterprise'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\BuildTools')
    )
    $vsRoot = $vsCandidates | Where-Object {
        (Test-Path (Join-Path $_ 'MSBuild\Current\Bin\amd64\MSBuild.exe') -PathType Leaf) -and
        (Test-Path (Join-Path $_ 'VC\Tools\MSVC') -PathType Container)
    } | Select-Object -First 1
    if ($vsRoot) { Write-Warning "vswhere did not report Visual Studio; using $vsRoot" }
}
if ($LASTEXITCODE -ne 0 -or ! $vsRoot) { throw 'Visual Studio 2022 with the x64 C++ toolset is required' }
$vsRoot = $vsRoot | Select-Object -First 1
$script = Join-Path $out 'bootstrap-build.cmd'
$text = @"
@echo off
call "$vsRoot\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /std:c++17 /EHsc /O2 /W3 /MT /DUNICODE /D_UNICODE /utf-8 /LD "$source" /Fo:"$out\bn_bootstrap.obj" /Fe:"$out\BnBootstrap.dll" /link kernel32.lib user32.lib
exit /b %errorlevel%
"@
$encoding = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText($script, $text.Replace("`n", "`r`n"), $encoding)
& cmd.exe /d /c "`"$script`""
if ($LASTEXITCODE -ne 0) { throw "bootstrap compilation failed (exit code $LASTEXITCODE)" }
$dll = Join-Path $out 'BnBootstrap.dll'
if (! (Test-Path $dll -PathType Leaf) -or (Get-Item $dll).Length -lt 10000) {
    throw "bootstrap was not generated: $dll"
}
Get-FileHash $dll -Algorithm SHA256 | Format-List
