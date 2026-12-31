#requires -Version 5.1
param(
    [Parameter(Mandatory = $true)]
    [string]$PackagePath,
    [string]$PluginsDir = "D:\Projects\Hiraeth\plugins",
    [string]$Validator = "",
    [switch]$Uninstall
)
$ErrorActionPreference = "Stop"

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

function Assert-SafePluginId([string]$id) {
    if ($id -notmatch '^[A-Za-z0-9_.-]{1,64}$') {
        throw "Invalid plugin id '$id' (expected ^[A-Za-z0-9_.-]{1,64}$)"
    }
    if ($id -eq '.' -or $id -eq '..') {
        throw "Invalid plugin id '$id'"
    }
}

if ($Uninstall) {
    if ($PackagePath -match '[\\/]') {
        throw "Uninstall expects a plugin id, not a path: $PackagePath"
    }
    Assert-SafePluginId $PackagePath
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
if (-not (Test-Path -LiteralPath $shaFile)) {
    throw "Missing SHA-256 sidecar: $shaFile (refusing to install unverified package)"
}
$expected = ((Get-Content -LiteralPath $shaFile -Raw).Trim() -split '\s+')[0].ToLowerInvariant()
if ($expected -notmatch '^[0-9a-f]{64}$') {
    throw "Malformed SHA-256 sidecar: $shaFile"
}
$actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $PackagePath).Hash.ToLowerInvariant()
if ($expected -ne $actual) {
    throw "SHA-256 mismatch for $PackagePath (expected $expected, got $actual)"
}
Write-Host "Verified SHA-256: $actual"

$leaf = [System.IO.Path]::GetFileNameWithoutExtension($PackagePath)
$id = $leaf -replace '-\d+\.\d+\.\d+$', ''
Assert-SafePluginId $id
$validatorExe = Resolve-ManifestValidator $Validator
$dest = Join-Path $PluginsDir $id
$zipTmp = Join-Path ([System.IO.Path]::GetTempPath()) ("hiraeth-install-" + [guid]::NewGuid().ToString("N") + ".zip")
New-Item -ItemType Directory -Path $PluginsDir -Force | Out-Null
$stageRoot = Join-Path $PluginsDir (".staging-" + $id + "-" + [guid]::NewGuid().ToString("N"))
$stage = Join-Path $stageRoot $id

Copy-Item -LiteralPath $PackagePath -Destination $zipTmp -Force
try {
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    Expand-Archive -LiteralPath $zipTmp -DestinationPath $stage -Force
} finally {
    if (Test-Path -LiteralPath $zipTmp) { Remove-Item -LiteralPath $zipTmp -Force }
}

try {
    $manifest = Join-Path $stage "widget.toml"
    if (-not (Test-Path -LiteralPath $manifest)) {
        throw "Invalid .hwidget package: missing widget.toml"
    }
    & $validatorExe $manifest
    if ($LASTEXITCODE -ne 0) {
        throw "Invalid .hwidget package: widget.toml failed shared contract validation"
    }
    $content = Get-Content -LiteralPath $manifest -Raw
    if ($content -notmatch '(?m)^\s*id\s*=\s*"([^"]+)"') {
        throw "Invalid .hwidget package: widget.toml missing [widget].id"
    }
    $manifestId = $Matches[1]
    Assert-SafePluginId $manifestId
    if ($manifestId -ne $id) {
        throw "Package filename id '$id' does not match manifest [widget].id '$manifestId'"
    }
    if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
    Move-Item -LiteralPath $stage -Destination $dest
    if (Test-Path -LiteralPath $stageRoot) { Remove-Item -LiteralPath $stageRoot -Recurse -Force }
    $manifest = Join-Path $dest "widget.toml"
} catch {
    if (Test-Path -LiteralPath $stageRoot) { Remove-Item -LiteralPath $stageRoot -Recurse -Force }
    throw
}

Write-Host "Installed plugin '$id' to $dest"
Get-Content -LiteralPath $manifest | Select-String -Pattern "^\s*(required|optional)\s*=" | ForEach-Object {
    Write-Host "  Capabilities: $($_.Line.Trim())"
}
