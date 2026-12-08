# Canonical data-root resolution shared by PowerShell installation tools.
# The equivalent native selection is in payload/src/NextNCMConfig.h.
function Format-NextNCMProfilePath([string]$value) {
    # Do not turn a drive/UNC root into a drive-relative path by trimming it.
    $root = [IO.Path]::GetPathRoot($value)
    if ($root -and [string]::Equals($value.TrimEnd('\', '/'), $root.TrimEnd('\', '/'),
            [StringComparison]::OrdinalIgnoreCase)) {
        return $root
    }
    return $value.TrimEnd('\', '/')
}

function Resolve-NextNCMDataPath {
    # Expand before testing emptiness or distinguishing default/custom roots,
    # matching nextncm_config::resolve_data_path(). Relative custom paths are
    # passed through, rather than resolved against a different process's CWD.
    $next = if ($env:NEXTNCM_PROFILE) { [Environment]::ExpandEnvironmentVariables($env:NEXTNCM_PROFILE) } else { '' }
    if ($next) { return Format-NextNCMProfilePath $next }
    $local = if ($env:LOCALAPPDATA) { [Environment]::ExpandEnvironmentVariables($env:LOCALAPPDATA) } else { '' }
    $legacy = if ($env:BETTERNCM_PROFILE) { [Environment]::ExpandEnvironmentVariables($env:BETTERNCM_PROFILE) } else { '' }
    if ($legacy) {
        $legacy = Format-NextNCMProfilePath $legacy
        if (! $local) { return $legacy }
        $legacyDefault = [IO.Path]::GetFullPath((Join-Path $local 'BetterNCM'))
        if ([string]::Equals([IO.Path]::GetFullPath($legacy), $legacyDefault, [StringComparison]::OrdinalIgnoreCase)) {
            return Join-Path $local 'NextNCM'
        }
        return $legacy
    }
    if ($local) { return Join-Path $local 'NextNCM' }
    $home = if ($env:USERPROFILE) { [Environment]::ExpandEnvironmentVariables($env:USERPROFILE) } else { '' }
    if ($home) { return Join-Path $home 'NextNCM' }
    return 'C:\NextNCM'
}
Export-ModuleMember -Function Resolve-NextNCMDataPath
