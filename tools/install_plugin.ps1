#requires -Version 5.1
param(
    [Parameter(Mandatory = $true)]
    [string]$PackagePath,
    [string]$PluginsDir = "D:\Projects\Hiraeth\plugins",
    [switch]$Uninstall
)
$ErrorActionPreference = "Stop"

if ($Uninstall) {
    $target = Join-Path $PluginsDir $PackagePath
    if (Test-Path -LiteralPath $target) {
        Remove-Item -LiteralPath $target -Recurse -Force
        Write-Host "Uninstalled plugin: $PackagePath"
    } else {
        Write-Warning "Plugin not found: $target"
    }
    exit 0
}

if (-not (Test-Path -LiteralPath $PackagePath)) {
    throw "Package not found: $PackagePath"
}

$shaFile = "$PackagePath.sha256"
if (Test-Path -LiteralPath $shaFile) {
    $expected = ((Get-Content -LiteralPath $shaFile -Raw).Trim() -split '\s+')[0].ToLowerInvariant()
    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $PackagePath).Hash.ToLowerInvariant()
    if ($expected -ne $actual) {
        throw "SHA-256 mismatch for $PackagePath (expected $expected, got $actual)"
    }
    Write-Host "Verified SHA-256: $actual"
} else {
    Write-Warning "No .sha256 sidecar found; skipping digest verification."
}

$leaf = [System.IO.Path]::GetFileNameWithoutExtension($PackagePath)
$id = $leaf -replace '-\d+\.\d+\.\d+$', ''
$dest = Join-Path $PluginsDir $id
$zipTmp = Join-Path ([System.IO.Path]::GetTempPath()) ("hiraeth-install-" + [guid]::NewGuid().ToString("N") + ".zip")

Copy-Item -LiteralPath $PackagePath -Destination $zipTmp -Force
if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
New-Item -ItemType Directory -Path $dest -Force | Out-Null
Expand-Archive -LiteralPath $zipTmp -DestinationPath $dest -Force
Remove-Item -LiteralPath $zipTmp -Force

$manifest = Join-Path $dest "widget.toml"
if (-not (Test-Path -LiteralPath $manifest)) {
    Remove-Item -LiteralPath $dest -Recurse -Force
    throw "Invalid .hwidget package: missing widget.toml"
}

Write-Host "Installed plugin '$id' to $dest"
Get-Content -LiteralPath $manifest | Select-String -Pattern "^\s*(required|optional)\s*=" | ForEach-Object {
    Write-Host "  Capabilities: $($_.Line.Trim())"
}
