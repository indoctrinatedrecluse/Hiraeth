#requires -Version 5.1
param(
    [Parameter(Mandatory = $true)]
    [string]$PluginDir,
    [string]$OutDir = "D:\Projects\Hiraeth\build\packages",
    [string]$Validator = ""
)
$ErrorActionPreference = "Stop"

function Assert-NoReparsePoints([string]$root) {
    $rootItem = Get-Item -LiteralPath $root -Force
    if ($rootItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
        throw "Refusing path containing reparse point/symlink: $root"
    }
    $stack = New-Object 'System.Collections.Generic.Stack[string]'
    $stack.Push($rootItem.FullName)
    while ($stack.Count -gt 0) {
        $cur = $stack.Pop()
        foreach ($child in Get-ChildItem -LiteralPath $cur -Force) {
            if ($child.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
                throw "Refusing path containing reparse point/symlink: $($child.FullName)"
            }
            if ($child.PSIsContainer) { $stack.Push($child.FullName) }
        }
    }
}

function Get-WidgetSectionValue([string]$content, [string]$key) {
    $section = [regex]::Match($content, '(?ms)^\s*\[widget\]\s*\r?$.*?(?=^\s*\[|\z)')
    if (-not $section.Success) { return $null }
    $m = [regex]::Match($section.Value, '(?m)^\s*' + [regex]::Escape($key) + '\s*=\s*"([^"]+)"')
    if (-not $m.Success) { return $null }
    return $m.Groups[1].Value
}

function Resolve-ManifestValidator([string]$Override) {
    if ($Override) {
        if (Test-Path -LiteralPath $Override) { return $Override }
        throw "Manifest validator not found at '$Override'"
    }
    $repoRoot = Split-Path -Parent $PSScriptRoot
    $candidates = @(
        (Join-Path $repoRoot "build\native\wde_validate_manifest.exe"),
        (Join-Path $repoRoot "build\wde_validate_manifest.exe")
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }
    throw "Shared manifest validator not found. Build it first with tools\build.ps1 (expected build\native\wde_validate_manifest.exe)."
}

if (-not (Test-Path -LiteralPath $PluginDir)) {
    throw "Plugin directory not found: $PluginDir"
}
$pluginRoot = (Get-Item -LiteralPath $PluginDir -Force).FullName.TrimEnd('\', '/')
$manifest = Join-Path $pluginRoot "widget.toml"
if (-not (Test-Path -LiteralPath $manifest)) {
    throw "Missing widget.toml in $PluginDir"
}
Assert-NoReparsePoints $pluginRoot

$validatorExe = Resolve-ManifestValidator $Validator
& $validatorExe $manifest
if ($LASTEXITCODE -ne 0) {
    throw "widget.toml failed shared contract validation: $manifest"
}

$content = Get-Content -LiteralPath $manifest -Raw
$id = Get-WidgetSectionValue $content "id"
if (-not $id) {
    throw "widget.toml missing required [widget].id"
}
$ver = Get-WidgetSectionValue $content "version"
if (-not $ver) { $ver = "0.1.0" }
if ($id -notmatch '^[A-Za-z0-9_.-]{1,64}$' -or $id -eq '.' -or $id -eq '..' -or $id.EndsWith('.')) {
    throw "widget.toml [widget].id '$id' must match ^[A-Za-z0-9_.-]{1,64}$ without trailing dots"
}
$dirName = Split-Path -Leaf $pluginRoot
if ($dirName -ne $id) {
    throw "Plugin directory name '$dirName' does not match [widget].id '$id'"
}
if ($ver -notmatch '^[A-Za-z0-9_.+-]{1,32}$') {
    throw "widget.toml [widget].version '$ver' contains unsupported characters"
}

$maxEntries = 128
$maxTotalBytes = 32L * 1024L * 1024L
$fileCount = 0
$totalBytes = 0L
$reservedRegex = '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\..*)?$'
$stack = New-Object 'System.Collections.Generic.Stack[string]'
$stack.Push($pluginRoot)
while ($stack.Count -gt 0) {
    $cur = $stack.Pop()
    foreach ($child in Get-ChildItem -LiteralPath $cur -Force) {
        if ($child.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
            throw "Refusing plugin directory containing reparse point/symlink: $($child.FullName)"
        }
        if ($child.Name -match ':' -or $child.Name -match '[. ]$' -or $child.Name -match $reservedRegex) {
            throw "Refusing plugin entry with unsafe Windows name: $($child.Name)"
        }
        if ($child.PSIsContainer) {
            $stack.Push($child.FullName)
        } else {
            $fileCount++
            if ($fileCount -gt $maxEntries) {
                throw "Refusing to package plugin with too many files ($fileCount > $maxEntries)"
            }
            $totalBytes += [int64]$child.Length
            if ($totalBytes -gt $maxTotalBytes) {
                throw "Refusing to package plugin exceeding maximum uncompressed size ($maxTotalBytes bytes)"
            }
        }
    }
}

# Warn on sensitive capabilities declared by the plugin manifest.
foreach ($cap in @("process", "network", "filesystem.read", "media")) {
    if ($content -match ('"' + [regex]::Escape($cap) + '"')) {
        Write-Warning "Plugin '$id' declares sensitive capability: '$cap' (requires explicit user grant)."
    }
}

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
if ((Get-Item -LiteralPath $OutDir -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
    throw "Refusing to write package into reparse point/symlink directory: $OutDir"
}
$pkgPath = Join-Path $OutDir "${id}-${ver}.hwidget"
$token = [guid]::NewGuid().ToString("N")
$zipTemp = Join-Path $OutDir ".tmp-${id}-${ver}-${token}.zip"
$pkgTemp = Join-Path $OutDir ".tmp-${id}-${ver}-${token}.hwidget"
$hash = ""
try {
    Compress-Archive -Path (Join-Path $pluginRoot "*") -DestinationPath $zipTemp -Force
    Move-Item -LiteralPath $zipTemp -Destination $pkgTemp
    if (Test-Path -LiteralPath $pkgPath) { Remove-Item -LiteralPath $pkgPath -Force }
    Move-Item -LiteralPath $pkgTemp -Destination $pkgPath

    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $pkgPath).Hash.ToLowerInvariant()
    Set-Content -Path "$pkgPath.sha256" -Value "$hash  $(Split-Path -Leaf $pkgPath)" -Encoding Ascii
} finally {
    if (Test-Path -LiteralPath $zipTemp) { Remove-Item -LiteralPath $zipTemp -Force }
    if (Test-Path -LiteralPath $pkgTemp) { Remove-Item -LiteralPath $pkgTemp -Force }
}

Write-Host "Packaged: $pkgPath"
Write-Host "SHA-256:  $hash"
