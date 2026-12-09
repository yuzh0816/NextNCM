[CmdletBinding()]
param(
    [string]$OutputDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\next-payload')
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$source = Join-Path $repo 'src\launcher\launcher.cc'
$resource = Join-Path $repo 'src\launcher\launcher.rc'
$icon = Join-Path $repo 'src\launcher\ncm.ico'
$out = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $out,$out\win | Out-Null
foreach ($file in $source,$resource,$icon) {
    if (! (Test-Path $file -PathType Leaf)) { throw "missing launcher input: $file" }
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -requires 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64' -property installationPath
if ($LASTEXITCODE -ne 0 -or ! $vsRoot) {
    $fallback = Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022\Community'
    if (Test-Path (Join-Path $fallback 'VC\Auxiliary\Build\vcvars64.bat')) {
        Write-Warning "vswhere did not report Visual Studio; using $fallback"
        $vsRoot = $fallback
    }
}
if (! $vsRoot) { throw 'Visual Studio 2022 with the x64 C++ toolset is required' }
$vsRoot = $vsRoot | Select-Object -First 1
$script = Join-Path $out 'launcher-build.cmd'
$flags = '/nologo /std:c++17 /EHsc /O2 /W3 /DUNICODE /D_UNICODE /utf-8'
$libraries = 'ole32.lib uuid.lib shell32.lib advapi32.lib user32.lib psapi.lib'
$text = @"
@echo off
call "$vsRoot\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
rc /nologo /I "$repo\src\launcher" /fo "$out\launcher.res" "$resource" || exit /b 1
cl $flags "$source" /Fo:"$out\launcher.obj" /Fe:"$out\nextncm-launcher.exe" /link /SUBSYSTEM:CONSOLE "$out\launcher.res" $libraries || exit /b 1
cl $flags "$source" /Fo:"$out\win\nextncm-launcherw.obj" /Fe:"$out\nextncm-launcherw.exe" /link /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup "$out\launcher.res" $libraries || exit /b 1
"@
$encoding = New-Object System.Text.UTF8Encoding($false)
[IO.File]::WriteAllText($script, $text.Replace("`n", "`r`n"), $encoding)
& cmd.exe /d /c "`"$script`""
if ($LASTEXITCODE -ne 0) { throw "launcher compilation failed (exit code $LASTEXITCODE)" }
foreach ($name in 'nextncm-launcher.exe','nextncm-launcherw.exe') {
    $file = Join-Path $out $name
    if (! (Test-Path $file -PathType Leaf) -or (Get-Item $file).Length -lt 10000) {
        throw "missing launcher output: $file"
    }
    Get-FileHash -Algorithm SHA256 $file | Format-List
}
