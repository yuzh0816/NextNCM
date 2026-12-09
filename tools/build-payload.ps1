[CmdletBinding()]
param(
    [string]$OutputDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\next-payload'),
    [string]$DependencyDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\payload-vcpkg-deps'),
    # This remains the fixed source registry snapshot from the original upstream CI.
    [string]$VcpkgRoot = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\vendor\vcpkg-extracted\vcpkg-69efe9cc2df0015f0bb2d37d55acde4a75c9a25b'),
    [string]$VcpkgToolRoot = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build\vendor\vcpkg-runtime\vcpkg-8f363bdc11359ede4bc51e5eb32a2617538049c8'),
    [string]$DownloadDirectory,
    [switch]$SkipDependencies
)

# Build the vendored BetterNCM 1.3.4 payload, without touching a running NCM.
# Windows PowerShell 5.1 and PowerShell 7 are supported. Generated files stay
# outside the source tree, except intentionally ignored vcpkg build metadata.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$payload = (Resolve-Path (Join-Path $repo 'payload')).Path
$out = [IO.Path]::GetFullPath($OutputDirectory)
$dependencies = [IO.Path]::GetFullPath($DependencyDirectory)
$registry = [IO.Path]::GetFullPath($VcpkgRoot)
$vcpkg = [IO.Path]::GetFullPath($VcpkgToolRoot)
$vcpkgRevision = '69efe9cc2df0015f0bb2d37d55acde4a75c9a25b'
$toolRevision = '8f363bdc11359ede4bc51e5eb32a2617538049c8'
$toolArchiveSha512 = 'BE8EF2CA00BA0C7E6ADC8662781D45A105DD0045A318F631CE7BDB34659AE7D9940B1F03630D433A53630FC70C72DE83E78A490979AF298180F848593C7DB3C5'
if (! $DownloadDirectory) {
    # Reuse the already verified source/tool archives from the original fixed
    # registry checkout instead of downloading duplicates.
    $DownloadDirectory = Join-Path $registry 'downloads'
}
$downloadCache = [IO.Path]::GetFullPath($DownloadDirectory)
$encoding = New-Object System.Text.UTF8Encoding($false)
New-Item -ItemType Directory -Force -Path $out,$dependencies,$downloadCache | Out-Null

function Test-NativeResult([string]$step) {
    if ($LASTEXITCODE -ne 0) { throw "$step failed (exit code $LASTEXITCODE)" }
}
function Get-VerifiedArchive(
    [string]$name,
    [string]$url,
    [string]$sha512,
    [ValidateSet('SHA256', 'SHA512')][string]$algorithm = 'SHA512'
) {
    $target = Join-Path $downloadCache $name
    if (Test-Path $target -PathType Leaf) {
        if ((Get-FileHash -Algorithm $algorithm $target).Hash.ToLowerInvariant() -eq $sha512) { return }
        throw "Existing untrusted archive (hash mismatch): $target"
    }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Write-Host "Downloading verified build tool: $name"
    & curl.exe -L --fail --silent --show-error --retry 2 --connect-timeout 15 --max-time 180 $url -o $target
    Test-NativeResult "download $name"
    if ((Get-FileHash -Algorithm $algorithm $target).Hash.ToLowerInvariant() -ne $sha512) {
        throw "Downloaded archive has the wrong hash: $target"
    }
}

Push-Location $payload
try {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (! (Test-Path $vswhere -PathType Leaf)) { throw "vswhere not found: $vswhere" }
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
    $msbuild = Join-Path $vsRoot 'MSBuild\Current\Bin\amd64\MSBuild.exe'
    if (! (Test-Path $msbuild -PathType Leaf)) { throw "MSBuild not found: $msbuild" }

    # Keep the original upstream CI registry snapshot available for both the
    # exact application port definitions and its already verified achives.
    if (! (Test-Path $registry -PathType Container)) {
        $vendor = Split-Path -Parent $registry
        New-Item -ItemType Directory -Force -Path $vendor | Out-Null
        $archive = Join-Path $vendor "vcpkg-$vcpkgRevision.zip"
        & curl.exe -L --fail --silent --show-error --retry 2 --connect-timeout 15 --max-time 240 "https://github.com/microsoft/vcpkg/archive/$vcpkgRevision.zip" -o $archive
        Test-NativeResult 'download vcpkg registry snapshot'
        $temporary = Join-Path $vendor 'vcpkg-extract'
        Expand-Archive -Path $archive -DestinationPath $temporary -Force
        if (Test-Path $registry) { throw "Unexpected existing vcpkg registry root: $registry" }
        Move-Item (Join-Path $temporary "vcpkg-$vcpkgRevision") $registry
    }
    if (! (Test-Path (Join-Path $registry 'ports\libiconv\vcpkg.json') -PathType Leaf)) {
        throw "Fixed vcpkg registry snapshot is incomplete: $registry"
    }

    # The upstream pinned executable no longer supports the current MSVC
    # toolset and its build-tool archives have been retired. Use a newer signed
    # vcpkg *build tool* with this same fixed registry snapshot. Application
    # dependency versions remain those from 69efe9c.
    if (! (Test-Path (Join-Path $vcpkg 'scripts\bootstrap.ps1') -PathType Leaf)) {
        $vendor = Split-Path -Parent $vcpkg
        New-Item -ItemType Directory -Force -Path $vendor | Out-Null
        $archive = Join-Path $vendor "vcpkg-$toolRevision.zip"
        if (! (Test-Path $archive -PathType Leaf)) {
            & curl.exe -L --fail --silent --show-error --retry 2 --connect-timeout 15 --max-time 600 "https://codeload.github.com/microsoft/vcpkg/zip/$toolRevision" -o $archive
            Test-NativeResult 'download pinned vcpkg build tool'
        }
        if ((Get-FileHash -Algorithm SHA512 $archive).Hash -ne $toolArchiveSha512) {
            throw "vcpkg build-tool archive hash mismatch: $archive"
        }
        Expand-Archive -Path $archive -DestinationPath $vendor -Force
    }
    $ports = Join-Path $vcpkg 'ports'
    if (! (Test-Path (Join-Path $vcpkg 'scripts\bootstrap.ps1') -PathType Leaf)) {
        throw "Invalid extracted vcpkg build-tool root: $vcpkg"
    }
    if ((Split-Path -Leaf $vcpkg) -ne "vcpkg-$toolRevision") {
        throw "Unexpected vcpkg build-tool root: $vcpkg"
    }
    # Apply the old registry's exact port recipes over the newer tool's port
    # directory. Without a moving baseline, vcpkg will select these fixed ports.
    $registryStamp = Join-Path $vcpkg '.nextncm-registry'
    $stamp = if (Test-Path $registryStamp -PathType Leaf) { (Get-Content $registryStamp -Raw).Trim() } else { '' }
    if ($stamp -ne $vcpkgRevision) {
        Copy-Item (Join-Path $registry 'ports\*') $ports -Recurse -Force
        [IO.File]::WriteAllText($registryStamp, $vcpkgRevision, $encoding)
    }

    # The 2023 ports call an old Meson that requires Python's removed
    # distutils module. Overlay only the current vcpkg *build helper* ports
    # from the pinned newer tool archive; the application port versions copied
    # above stay exactly as they were.
    $toolPortsOverlay = Join-Path $repo 'build\vendor\vcpkg-tool-ports'
    $overlayStamp = Join-Path $toolPortsOverlay '.nextncm-overlay-source'
    $overlayStampValue = if (Test-Path $overlayStamp -PathType Leaf) {
        (Get-Content $overlayStamp -Raw).Trim()
    } else { '' }
    if ($overlayStampValue -ne $toolRevision) {
        $toolArchive = Join-Path (Split-Path -Parent $vcpkg) "vcpkg-$toolRevision.zip"
        if (! (Test-Path $toolArchive -PathType Leaf)) {
            & curl.exe -L --fail --silent --show-error --retry 2 --connect-timeout 15 --max-time 600 "https://codeload.github.com/microsoft/vcpkg/zip/$toolRevision" -o $toolArchive
            Test-NativeResult 'download pinned vcpkg build-tool archive'
        }
        if ((Get-FileHash -Algorithm SHA512 $toolArchive).Hash -ne $toolArchiveSha512) {
            throw "vcpkg build-tool archive hash mismatch: $toolArchive"
        }
        $overlayRoot = [IO.Path]::GetFullPath($toolPortsOverlay)
        $vendorRoot = [IO.Path]::GetFullPath((Join-Path $repo 'build\vendor'))
        if (! $overlayRoot.StartsWith($vendorRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw "Unexpected tool-port overlay path: $overlayRoot"
        }
        if (Test-Path $overlayRoot) {
            $overlayItem = Get-Item $overlayRoot -Force
            if ($overlayItem.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Refusing to replace a reparse-point overlay: $overlayRoot"
            }
            Remove-Item -LiteralPath $overlayRoot -Recurse -Force
        }
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $zip = [IO.Compression.ZipFile]::OpenRead($toolArchive)
        try {
            foreach ($portName in 'vcpkg-tool-meson', 'vcpkg-cmake-get-vars', 'vcpkg-cmake', 'vcpkg-cmake-config') {
                $prefix = "vcpkg-$toolRevision/ports/$portName/"
                $entries = @($zip.Entries | Where-Object { $_.FullName.StartsWith($prefix, [StringComparison]::Ordinal) -and $_.Name })
                if (! ($entries | Where-Object { $_.FullName -eq "${prefix}vcpkg.json" })) {
                    throw "Pinned build helper port is missing: $portName"
                }
                foreach ($entry in $entries) {
                    $relative = $entry.FullName.Substring($prefix.Length).Replace('/', '\')
                    $destination = [IO.Path]::GetFullPath((Join-Path (Join-Path $overlayRoot $portName) $relative))
                    if (! $destination.StartsWith($overlayRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
                        throw "Unsafe path in pinned tool archive: $($entry.FullName)"
                    }
                    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
                    [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $destination, $true)
                }
            }
        } finally {
            $zip.Dispose()
        }
        [IO.File]::WriteAllText($overlayStamp, $toolRevision, $encoding)
    }

    $bootstrap = Join-Path $vcpkg 'scripts\bootstrap.ps1'
    if (! (Test-Path $bootstrap -PathType Leaf)) { throw "Missing vcpkg bootstrap: $bootstrap" }
    $vcpkgExe = Join-Path $vcpkg 'vcpkg.exe'
    if (! (Test-Path $vcpkgExe -PathType Leaf)) {
        & (Join-Path $vcpkg 'bootstrap-vcpkg.bat') -disableMetrics
        Test-NativeResult 'vcpkg bootstrap'
    } else {
        # Avoid the bootstrap helper's unconditional GitHub re-download.
        # The existing executable is still rejected below unless its
        # Authenticode signature is valid.
        Write-Host "Using existing vcpkg executable: $vcpkgExe"
    }
    & $vcpkgExe version
    Test-NativeResult 'vcpkg version'
    $signature = Get-AuthenticodeSignature $vcpkgExe
    if ($signature.Status -ne 'Valid') { throw "vcpkg has an invalid Microsoft signature: $vcpkgExe" }

    # Retain the native pkg-config override used by the original build. It only
    # affects host `.pc` file handling, not payload code or linked library APIs.
    Get-VerifiedArchive 'pkg-config-lite-0.28.zip' `
        'https://downloads.sourceforge.net/project/pkgconfiglite/0.28-1/pkg-config-lite-0.28-1_bin-win32.zip' `
        '2038c49d23b5ca19e2218ca89f06df18fe6d870b4c6b54c0498548ef88771f6f' 'SHA256'
    $pkgConfigRoot = Join-Path $repo 'build\vendor\pkg-config-lite'
    $pkgConfig = Join-Path $pkgConfigRoot 'pkg-config-lite-0.28-1\bin\pkg-config.exe'
    if (! (Test-Path $pkgConfig -PathType Leaf)) {
        Expand-Archive (Join-Path $downloadCache 'pkg-config-lite-0.28.zip') $pkgConfigRoot -Force
    }
    & $pkgConfig --version
    Test-NativeResult 'native pkg-config'
    $env:PKG_CONFIG = $pkgConfig
    # The fixed 2023 port recipes include upstream projects whose CMake minimum
    # predates CMake 4. This compatibility floor is build-only; it does not alter
    # the payload, its dependency versions, or the APIs of the resulting DLL.
    $env:CMAKE_POLICY_VERSION_MINIMUM = '3.5'
    # vcpkg strips inherited variables from compiler subprocesses unless their
    # names are explicitly retained. Never apply these to the user globally.
    $env:VCPKG_KEEP_ENV_VARS = 'PKG_CONFIG;CMAKE_POLICY_VERSION_MINIMUM'
    $env:VCPKG_ROOT = $vcpkg
    $env:VCPKG_DOWNLOADS = $downloadCache
    $env:VCPKG_DISABLE_METRICS = '1'
    if (! $SkipDependencies) {
        & $vcpkgExe env "--vcpkg-root=$vcpkg" --triplet x64-windows 'cmd.exe /c echo VCPKG_ENV_OK'
        Test-NativeResult 'vcpkg compiler detection'
        & $vcpkgExe install "--vcpkg-root=$vcpkg" "--x-manifest-root=$payload" `
            "--overlay-ports=$toolPortsOverlay" --triplet=x64-windows "--x-install-root=$dependencies"
        Test-NativeResult 'vcpkg dependency installation'
    }
    if (! (Test-Path (Join-Path $dependencies 'x64-windows\lib') -PathType Container)) {
        throw "Native libraries are missing at $dependencies"
    }

    $framework = Join-Path $payload 'src\js-framework'
    $esbuild = Join-Path $framework 'node_modules\@esbuild\win32-x64\esbuild.exe'
    if (! (Test-Path $esbuild -PathType Leaf)) {
        Push-Location $framework
        try {
            & npm.cmd install --no-audit --no-fund
            Test-NativeResult 'framework npm install'
        } finally {
            Pop-Location
        }
    }
    # Some constrained automation shells forbid Node child-process pipes.
    # Invoke esbuild's already installed native executable directly instead.
    # esbuild writes a harmless ANSI-reset line to stderr even on success, and
    # Windows PowerShell 5.1 would turn that into a terminating error under the
    # script's Stop preference. Capture both streams without treating them as
    # failures, then decide from the native exit code.
    Push-Location $framework
    $savedPreference = $ErrorActionPreference
    $esbuildExit = -1
    try {
        $ErrorActionPreference = 'Continue'
        $esbuildOutput = & $esbuild (Join-Path $framework 'src\index.ts') --minify --bundle --sourcemap `
            --loader:.png=dataurl --target=chrome91 "--outfile=$payload\src\framework.js" 2>&1
        $esbuildExit = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $savedPreference
        Pop-Location
    }
    if ($esbuildExit -ne 0) {
        $esbuildOutput | ForEach-Object { Write-Host $_ }
        throw "framework compilation failed (exit code $esbuildExit)"
    }
    foreach ($name in 'framework.js', 'framework.css') {
        $file = Join-Path $payload "src\$name"
        if (! (Test-Path $file -PathType Leaf) -or (Get-Item $file).Length -lt 1000) {
            throw "Missing or empty compiled resource: $file"
        }
    }

    $devScript = Join-Path $out 'data-path-tests.cmd'
    $testCode = @"
@echo off
call "$vsRoot\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /W3 /MT /I"$payload\src" "$payload\tests\DataPathTests.cpp" /Fo"$out\DataPathTests.obj" /Fe"$out\DataPathTests.exe" /link kernel32.lib
exit /b %errorlevel%
"@
    [IO.File]::WriteAllText($devScript, $testCode.Replace("`n", "`r`n"), $encoding)
    & cmd.exe /d /c "`"$devScript`""
    Test-NativeResult 'data-root test compilation'
    & (Join-Path $out 'DataPathTests.exe')
    Test-NativeResult 'data-root selection tests'

    $cef = Join-Path $payload 'src\3rd\libcef\include\cef_version.h'
    $cefText = [IO.File]::ReadAllText($cef)
    if ($cefText -notmatch 'CEF_VERSION "91.1.23\+g04c8d56\+chromium-91.0.4472.164"') {
        throw "Vendored CEF headers do not match CEF 91.1.23"
    }

    Write-Host "Building NextNCM payload into $out"
    & $msbuild (Join-Path $payload 'BetterNCMII.vcxproj') `
        '/t:Build' '/p:Configuration=Release' '/p:Platform=x64' `
        "/p:NextNCMDependencyRoot=$dependencies" '/p:NextNCMPrebuiltFramework=true' `
        '/p:VcpkgEnableManifest=false' '/p:VcpkgEnabled=false' `
        "/p:OutDir=$out/" "/p:IntDir=$out\obj/" '/m' '/nodeReuse:false' '/verbosity:minimal'
    Test-NativeResult 'NextNCM payload compilation'
    $dll = Join-Path $out 'BetterNCMII.dll'
    if (! (Test-Path $dll -PathType Leaf) -or (Get-Item $dll).Length -lt 100000) {
        throw "The expected native payload was not generated: $dll"
    }
    Write-Host "Built: $dll"
    Get-FileHash -Algorithm SHA256 $dll | Format-List
    & (Join-Path $PSScriptRoot 'build-bootstrap.ps1') -OutputDirectory $out
    if (! (Test-Path (Join-Path $out 'BnBootstrap.dll') -PathType Leaf)) {
        throw 'The matching x64 bootstrap was not generated'
    }
} finally {
    Pop-Location
}
