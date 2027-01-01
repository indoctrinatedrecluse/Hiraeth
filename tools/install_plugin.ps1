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
    if ($id -eq '.' -or $id -eq '..' -or $id.EndsWith('.')) {
        throw "Invalid plugin id '$id'"
    }
}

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

if ($Uninstall) {
    if ($PackagePath -match '[\\/]') {
        throw "Uninstall expects a plugin id, not a path: $PackagePath"
    }
    Assert-SafePluginId $PackagePath
    if (Test-Path -LiteralPath $PluginsDir) {
        $pluginsItem = Get-Item -LiteralPath $PluginsDir -Force
        if (-not $pluginsItem.PSIsContainer) {
            throw "Plugins directory is not a directory: $PluginsDir"
        }
        if ($pluginsItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
            throw "Refusing to uninstall from reparse point/symlink plugins directory: $PluginsDir"
        }
    }
    $target = Join-Path $PluginsDir $PackagePath
    $targetItem = Get-Item -LiteralPath $target -Force -ErrorAction SilentlyContinue
    if (-not $targetItem) {
        Write-Warning "Plugin not found: $target"
        exit 0
    }
    if ($targetItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
        throw "Refusing to uninstall reparse point/symlink plugin directory: $target"
    }
    if (-not $targetItem.PSIsContainer) {
        throw "Refusing to uninstall non-directory plugin path: $target"
    }
    Assert-NoReparsePoints $target
    Remove-Item -LiteralPath $target -Recurse -Force
    Write-Host "Uninstalled plugin: $PackagePath"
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
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $stageFull = [System.IO.Path]::GetFullPath($stage).TrimEnd('\', '/') + [System.IO.Path]::DirectorySeparatorChar
    $maxEntries = 128
    $maxTotalBytes = 32L * 1024L * 1024L
    $zip = [System.IO.Compression.ZipFile]::OpenRead($zipTmp)
    try {
        if ($zip.Entries.Count -gt $maxEntries) {
            throw "Refusing .hwidget with too many entries ($($zip.Entries.Count) > $maxEntries)"
        }
        $totalBytes = 0L
        $seenEntries = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
        $reservedRegex = '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\..*)?$'
        foreach ($entry in $zip.Entries) {
            $rawName = $entry.FullName
            if ($rawName -match ':') {
                throw "Refusing .hwidget entry containing colon/ADS: $rawName"
            }
            $rel = $rawName -replace '/', [System.IO.Path]::DirectorySeparatorChar
            if ([string]::IsNullOrWhiteSpace($rel)) { continue }
            if ([System.IO.Path]::IsPathRooted($rel)) {
                throw "Refusing .hwidget entry with rooted path: $rawName"
            }
            $segments = $rel -split '[\\/]'
            foreach ($seg in $segments) {
                if ([string]::IsNullOrEmpty($seg)) { continue }
                if ($seg -eq '..' -or $seg -eq '.') {
                    throw "Refusing .hwidget entry with path traversal segment: $rawName"
                }
                if ($seg -match '[. ]$') {
                    throw "Refusing .hwidget entry with trailing dot/space: $rawName"
                }
                if ($seg -match $reservedRegex) {
                    throw "Refusing .hwidget entry with reserved Windows device name: $rawName"
                }
            }
            $targetPath = [System.IO.Path]::GetFullPath((Join-Path $stage $rel))
            if (-not $targetPath.StartsWith($stageFull, [System.StringComparison]::OrdinalIgnoreCase)) {
                throw "Refusing .hwidget entry escaping staging directory: $rawName"
            }
            if ($rawName.EndsWith('/') -or $rawName.EndsWith('\')) {
                New-Item -ItemType Directory -Path $targetPath -Force | Out-Null
                continue
            }
            if (-not $seenEntries.Add($targetPath)) {
                throw "Refusing .hwidget containing duplicate entry: $rawName"
            }
            $parentDir = Split-Path -Parent $targetPath
            if ($parentDir) { New-Item -ItemType Directory -Path $parentDir -Force | Out-Null }
            $inStream = $entry.Open()
            try {
                $outStream = [System.IO.FileStream]::new($targetPath, [System.IO.FileMode]::CreateNew, [System.IO.FileAccess]::Write, [System.IO.FileShare]::None)
                try {
                    $buffer = New-Object byte[] 65536
                    while (($read = $inStream.Read($buffer, 0, $buffer.Length)) -gt 0) {
                        $totalBytes += [int64]$read
                        if ($totalBytes -gt $maxTotalBytes) {
                            throw "Refusing .hwidget exceeding maximum uncompressed size ($maxTotalBytes bytes)"
                        }
                        $outStream.Write($buffer, 0, $read)
                    }
                } finally {
                    $outStream.Dispose()
                }
            } finally {
                $inStream.Dispose()
            }
        }
    } finally {
        $zip.Dispose()
    }
    Assert-NoReparsePoints $stage
} catch {
    if (Test-Path -LiteralPath $stageRoot) { Remove-Item -LiteralPath $stageRoot -Recurse -Force }
    throw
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
    $manifestId = Get-WidgetSectionValue $content "id"
    if (-not $manifestId) {
        throw "Invalid .hwidget package: widget.toml missing [widget].id"
    }
    Assert-SafePluginId $manifestId
    if ($manifestId -ne $id) {
        throw "Package filename id '$id' does not match manifest [widget].id '$manifestId'"
    }
    if (Test-Path -LiteralPath $PluginsDir) {
        $pluginsItem = Get-Item -LiteralPath $PluginsDir -Force
        if ($pluginsItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
            throw "Refusing to install into reparse point/symlink plugins directory: $PluginsDir"
        }
    }
    $backup = Join-Path $PluginsDir (".backup-" + $id + "-" + [guid]::NewGuid().ToString("N"))
    $movedOld = $false
    $installed = $false
    try {
        if (Test-Path -LiteralPath $dest) {
            $destItem = Get-Item -LiteralPath $dest -Force
            if ($destItem.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
                throw "Refusing to replace reparse point/symlink plugin directory: $dest"
            }
            Assert-NoReparsePoints $dest
            Move-Item -LiteralPath $dest -Destination $backup
            $movedOld = $true
        }
        try {
            Move-Item -LiteralPath $stage -Destination $dest
            $installed = $true
        } catch {
            if ($movedOld -and (Test-Path -LiteralPath $backup)) {
                if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
                Move-Item -LiteralPath $backup -Destination $dest
            }
            throw
        }
    } finally {
        if ($installed -and $movedOld -and (Test-Path -LiteralPath $backup)) {
            Remove-Item -LiteralPath $backup -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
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
