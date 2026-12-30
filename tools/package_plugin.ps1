#requires -Version 5.1
param(
    [Parameter(Mandatory = $true)]
    [string]$PluginDir,
    [string]$OutDir = "D:\Projects\Hiraeth\build\packages"
)
$ErrorActionPreference = "Stop"

$manifest = Join-Path $PluginDir "widget.toml"
if (-not (Test-Path -LiteralPath $manifest)) {
    throw "Missing widget.toml in $PluginDir"
}

$content = Get-Content -LiteralPath $manifest -Raw
if ($content -notmatch '(?m)^\s*id\s*=\s*"([^"]+)"') {
    throw "widget.toml missing required [widget].id"
}
$id = $Matches[1]
$ver = if ($content -match '(?m)^\s*version\s*=\s*"([^"]+)"') { $Matches[1] } else { "0.1.0" }

# Warn on sensitive capabilities declared by the plugin manifest.
foreach ($cap in @("process", "network", "filesystem.write")) {
    if ($content -match ('"' + [regex]::Escape($cap) + '"')) {
        Write-Warning "Plugin '$id' declares sensitive capability: '$cap' (requires explicit user grant)."
    }
}

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$pkgPath = Join-Path $OutDir "${id}-${ver}.hwidget"
$zipTemp = Join-Path $OutDir "${id}-${ver}.zip"
if (Test-Path $zipTemp) { Remove-Item $zipTemp -Force }
if (Test-Path $pkgPath) { Remove-Item $pkgPath -Force }

Compress-Archive -Path (Join-Path $PluginDir "*") -DestinationPath $zipTemp -Force
Move-Item -Path $zipTemp -Destination $pkgPath -Force

$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $pkgPath).Hash.ToLowerInvariant()
Set-Content -Path "$pkgPath.sha256" -Value "$hash  $(Split-Path -Leaf $pkgPath)" -Encoding Ascii

Write-Host "Packaged: $pkgPath"
Write-Host "SHA-256:  $hash"
