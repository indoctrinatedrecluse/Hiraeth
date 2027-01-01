param(
    [string]$RepoRoot = "",
    [string]$Validator = ""
)
$ErrorActionPreference = "Stop"

if (-not $RepoRoot) {
    $RepoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
}
$packageScript = Join-Path $RepoRoot "tools\package_plugin.ps1"
$installScript = Join-Path $RepoRoot "tools\install_plugin.ps1"
if (-not $Validator) {
    $Validator = Join-Path $RepoRoot "build\native\wde_validate_manifest.exe"
}
if (-not (Test-Path -LiteralPath $packageScript)) { throw "Missing $packageScript" }
if (-not (Test-Path -LiteralPath $installScript)) { throw "Missing $installScript" }
if (-not (Test-Path -LiteralPath $Validator)) { throw "Missing validator: $Validator" }

$script:failures = 0
function Check([bool]$Condition, [string]$Message) {
    if ($Condition) {
        Write-Host "  [PASS] $Message"
    } else {
        Write-Host "  [FAIL] $Message"
        $script:failures++
    }
}

function Invoke-AuditScript([string]$Script, [string[]]$Arguments) {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Script @Arguments 2>&1
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previous
    }
    return @{ Code = $code; Output = (($output | Out-String).Trim()) }
}

function Write-AuditManifest([string]$Dir, [string]$Id, [string]$Name, [string]$Version, [string]$Width = "120") {
    New-Item -ItemType Directory -Path $Dir -Force | Out-Null
    $text = @"
[widget]
id = "$Id"
name = "$Name"
version = "$Version"
schema_version = 1

[window]
x = 40
y = 40
width = $Width
height = 80

[render]
refresh_ms = 1000

[capabilities]
required = ["clock"]
optional = []

[[element]]
id = "label"
type = "text"
x = 4
y = 4
w = 80
h = 20
text = "audit"
"@
    Set-Content -LiteralPath (Join-Path $Dir "widget.toml") -Value $text -Encoding Ascii
}

function Write-ShaSidecar([string]$Path) {
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash.ToLowerInvariant()
    Set-Content -LiteralPath "$Path.sha256" -Value "$hash  $(Split-Path -Leaf $Path)" -Encoding Ascii
}

function New-AuditZip([string]$Path, [object[]]$Entries) {
    if (Test-Path -LiteralPath $Path) { Remove-Item -LiteralPath $Path -Force }
    if (Test-Path -LiteralPath "$Path.sha256") { Remove-Item -LiteralPath "$Path.sha256" -Force }
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [System.IO.Compression.ZipFile]::Open($Path, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($entryInfo in $Entries) {
            $entry = $zip.CreateEntry([string]$entryInfo.Name)
            $stream = $entry.Open()
            try {
                if ($entryInfo.ContainsKey('Zeros')) {
                    $chunk = New-Object byte[] 65536
                    [long]$remaining = [long]$entryInfo.Zeros
                    while ($remaining -gt 0) {
                        $n = [int][Math]::Min([long]$chunk.Length, $remaining)
                        $stream.Write($chunk, 0, $n)
                        $remaining -= $n
                    }
                } else {
                    $bytes = [System.Text.Encoding]::UTF8.GetBytes([string]$entryInfo.Content)
                    $stream.Write($bytes, 0, $bytes.Length)
                }
            } finally {
                $stream.Dispose()
            }
        }
    } finally {
        $zip.Dispose()
    }
    Write-ShaSidecar $Path
}

$root = Join-Path ([System.IO.Path]::GetTempPath()) ("hiraeth-tooling-test-" + [guid]::NewGuid().ToString("N"))
$src = Join-Path $root "src"
$out = Join-Path $root "packages"
$pluginsDir = Join-Path $root "plugins"
$junctionPaths = @()
New-Item -ItemType Directory -Path $root -Force | Out-Null

try {
    $goodDir = Join-Path $src "audittool"
    Write-AuditManifest $goodDir "audittool" "Audit Tool" "1.0.0"
    Set-Content -LiteralPath (Join-Path $goodDir "extra.txt") -Value "v1" -Encoding Ascii

    $r = Invoke-AuditScript $packageScript @("-PluginDir", $goodDir, "-OutDir", $out, "-Validator", $Validator)
    $pkg = Join-Path $out "audittool-1.0.0.hwidget"
    Check ($r.Code -eq 0 -and (Test-Path -LiteralPath $pkg) -and (Test-Path -LiteralPath "$pkg.sha256")) "package_plugin packages a valid plugin with sidecar"
    $tmpLeft = @(Get-ChildItem -LiteralPath $out -Force | Where-Object { $_.Name -like ".tmp-*" })
    Check ($tmpLeft.Count -eq 0) "package_plugin leaves no temporary artifacts"

    $badManifestDir = Join-Path $src "badmanifest"
    Write-AuditManifest $badManifestDir "badmanifest" "Bad Manifest" "1.0.0" '"wide"'
    $r = Invoke-AuditScript $packageScript @("-PluginDir", $badManifestDir, "-OutDir", $out, "-Validator", $Validator)
    $badPkgs = @(Get-ChildItem -LiteralPath $out -Force -Filter "badmanifest-*" -ErrorAction SilentlyContinue)
    Check ($r.Code -ne 0 -and $badPkgs.Count -eq 0) "package_plugin rejects manifest failing shared validator"

    $mismatchDir = Join-Path $src "mismatchdir"
    Write-AuditManifest $mismatchDir "otherid" "Mismatch" "1.0.0"
    $r = Invoke-AuditScript $packageScript @("-PluginDir", $mismatchDir, "-OutDir", $out, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $out "otherid-1.0.0.hwidget"))) "package_plugin rejects directory/manifest id mismatch"

    $tooManyDir = Join-Path $src "toomany"
    Write-AuditManifest $tooManyDir "toomany" "Too Many" "1.0.0"
    for ($i = 0; $i -lt 128; $i++) {
        Set-Content -LiteralPath (Join-Path $tooManyDir ("f{0}.txt" -f $i)) -Value "x" -Encoding Ascii
    }
    $r = Invoke-AuditScript $packageScript @("-PluginDir", $tooManyDir, "-OutDir", $out, "-Validator", $Validator)
    Check ($r.Code -ne 0) "package_plugin rejects plugin with too many files"

    $r = Invoke-AuditScript $installScript @("-PackagePath", $pkg, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    $installedManifest = Join-Path $pluginsDir "audittool\widget.toml"
    Check ($r.Code -eq 0 -and (Test-Path -LiteralPath $installedManifest)) "install_plugin installs verified package"
    Check ((Get-Content -LiteralPath (Join-Path $pluginsDir "audittool\extra.txt") -Raw).Trim() -eq "v1") "install_plugin extracts package payload"

    $noSidecar = Join-Path $root "nosidecar-1.0.0.hwidget"
    Copy-Item -LiteralPath $pkg -Destination $noSidecar -Force
    $r = Invoke-AuditScript $installScript @("-PackagePath", $noSidecar, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "nosidecar"))) "install_plugin rejects package missing SHA-256 sidecar"

    $badHash = Join-Path $root "badhash-1.0.0.hwidget"
    Copy-Item -LiteralPath $pkg -Destination $badHash -Force
    Set-Content -LiteralPath "$badHash.sha256" -Value ("0" * 64 + "  badhash-1.0.0.hwidget") -Encoding Ascii
    $r = Invoke-AuditScript $installScript @("-PackagePath", $badHash, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "badhash"))) "install_plugin rejects SHA-256 mismatch"

    $malformed = Join-Path $root "malformed-1.0.0.hwidget"
    Copy-Item -LiteralPath $pkg -Destination $malformed -Force
    Set-Content -LiteralPath "$malformed.sha256" -Value "not-a-hash" -Encoding Ascii
    $r = Invoke-AuditScript $installScript @("-PackagePath", $malformed, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "malformed"))) "install_plugin rejects malformed SHA-256 sidecar"

    $evilZip = Join-Path $root "evil-1.0.0.hwidget"
    New-AuditZip $evilZip @(@{ Name = "../evil.txt"; Content = "x" })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $evilZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "evil")) -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "evil.txt"))) "install_plugin rejects path traversal entry"

    New-AuditZip $evilZip @(@{ Name = "/evil.txt"; Content = "x" })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $evilZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "evil"))) "install_plugin rejects rooted entry"

    New-AuditZip $evilZip @(@{ Name = "widget.toml:stream"; Content = "x" })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $evilZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "evil"))) "install_plugin rejects colon/ADS entry"

    New-AuditZip $evilZip @(@{ Name = "CON"; Content = "x" })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $evilZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "evil"))) "install_plugin rejects reserved device name entry"

    New-AuditZip $evilZip @(@{ Name = "evil."; Content = "x" })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $evilZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "evil"))) "install_plugin rejects trailing-dot entry"

    New-AuditZip $evilZip @(@{ Name = "widget.toml"; Content = "a" }, @{ Name = "widget.toml"; Content = "b" })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $evilZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "evil"))) "install_plugin rejects duplicate file entries"

    $bigZip = Join-Path $root "bigpkg-1.0.0.hwidget"
    New-AuditZip $bigZip @(@{ Name = "widget.toml"; Content = "x" }, @{ Name = "big.bin"; Zeros = 33L * 1024L * 1024L })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $bigZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "bigpkg"))) "install_plugin rejects package exceeding uncompressed size limit"

    $manyEntries = @()
    for ($i = 0; $i -lt 129; $i++) {
        $manyEntries += @{ Name = ("f{0}.txt" -f $i); Content = "x" }
    }
    $manyZip = Join-Path $root "manypkg-1.0.0.hwidget"
    New-AuditZip $manyZip $manyEntries
    $r = Invoke-AuditScript $installScript @("-PackagePath", $manyZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "manypkg"))) "install_plugin rejects package exceeding entry count limit"

    $noManifest = Join-Path $root "nomanifest-1.0.0.hwidget"
    New-AuditZip $noManifest @(@{ Name = "readme.txt"; Content = "x" })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $noManifest, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "nomanifest"))) "install_plugin rejects package missing widget.toml"

    $invalidPkgDir = Join-Path $src "invalidpkg"
    Write-AuditManifest $invalidPkgDir "invalidpkg" "Invalid Pkg" "1.0.0" '"wide"'
    $invalidContent = Get-Content -LiteralPath (Join-Path $invalidPkgDir "widget.toml") -Raw
    $invalidZip = Join-Path $root "invalidpkg-1.0.0.hwidget"
    New-AuditZip $invalidZip @(@{ Name = "widget.toml"; Content = $invalidContent })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $invalidZip, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "invalidpkg"))) "install_plugin rejects manifest failing shared validator"

    $wrongName = Join-Path $root "wrongname-1.0.0.hwidget"
    $validContent = Get-Content -LiteralPath (Join-Path $goodDir "widget.toml") -Raw
    New-AuditZip $wrongName @(@{ Name = "widget.toml"; Content = $validContent })
    $r = Invoke-AuditScript $installScript @("-PackagePath", $wrongName, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -ne 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "wrongname")) -and (Test-Path -LiteralPath $installedManifest)) "install_plugin rejects filename/manifest id mismatch without touching existing plugin"

    Set-Content -LiteralPath (Join-Path $goodDir "extra.txt") -Value "v2" -Encoding Ascii
    $r = Invoke-AuditScript $packageScript @("-PluginDir", $goodDir, "-OutDir", $out, "-Validator", $Validator)
    Check ($r.Code -eq 0) "package_plugin repackages updated plugin"
    $r = Invoke-AuditScript $installScript @("-PackagePath", $pkg, "-PluginsDir", $pluginsDir, "-Validator", $Validator)
    Check ($r.Code -eq 0 -and (Get-Content -LiteralPath (Join-Path $pluginsDir "audittool\extra.txt") -Raw).Trim() -eq "v2") "install_plugin atomically replaces existing plugin"
    $installLeft = @(Get-ChildItem -LiteralPath $pluginsDir -Force | Where-Object { $_.Name -like ".staging-*" -or $_.Name -like ".backup-*" })
    Check ($installLeft.Count -eq 0) "install_plugin leaves no staging or backup directories"

    $outsideDir = Join-Path $root "outside"
    New-Item -ItemType Directory -Path $outsideDir -Force | Out-Null
    $keepFile = Join-Path $outsideDir "keep.txt"
    Set-Content -LiteralPath $keepFile -Value "keep" -Encoding Ascii
    $r = Invoke-AuditScript $installScript @("-Uninstall", "-PackagePath", "..\outside", "-PluginsDir", $pluginsDir)
    Check ($r.Code -ne 0 -and (Test-Path -LiteralPath $keepFile)) "install_plugin uninstall rejects path arguments"

    $outsidePluginDir = Join-Path $outsideDir "junctionroot"
    New-Item -ItemType Directory -Path $outsidePluginDir -Force | Out-Null
    $outsideVictim = Join-Path $outsidePluginDir "victim.txt"
    Set-Content -LiteralPath $outsideVictim -Value "victim" -Encoding Ascii
    $junctionPlugins = Join-Path $root "plugins-junction"
    New-Item -ItemType Junction -Path $junctionPlugins -Target $outsideDir | Out-Null
    $junctionPaths += $junctionPlugins
    $r = Invoke-AuditScript $installScript @("-Uninstall", "-PackagePath", "junctionroot", "-PluginsDir", $junctionPlugins)
    Check ($r.Code -ne 0 -and (Test-Path -LiteralPath $keepFile) -and (Test-Path -LiteralPath $outsideVictim)) "install_plugin uninstall rejects reparse-point plugins directory"

    $targetJunction = Join-Path $pluginsDir "linkplugin"
    New-Item -ItemType Junction -Path $targetJunction -Target $outsideDir | Out-Null
    $junctionPaths += $targetJunction
    $r = Invoke-AuditScript $installScript @("-Uninstall", "-PackagePath", "linkplugin", "-PluginsDir", $pluginsDir)
    Check ($r.Code -ne 0 -and (Test-Path -LiteralPath $keepFile) -and (Test-Path -LiteralPath $targetJunction)) "install_plugin uninstall rejects reparse-point plugin directory"

    $nestedPluginDir = Join-Path $pluginsDir "nestedplugin"
    New-Item -ItemType Directory -Path $nestedPluginDir -Force | Out-Null
    $nestedFile = Join-Path $nestedPluginDir "nested.txt"
    Set-Content -LiteralPath $nestedFile -Value "nested" -Encoding Ascii
    $nestedJunction = Join-Path $nestedPluginDir "link"
    New-Item -ItemType Junction -Path $nestedJunction -Target $outsideDir | Out-Null
    $junctionPaths += $nestedJunction
    $r = Invoke-AuditScript $installScript @("-Uninstall", "-PackagePath", "nestedplugin", "-PluginsDir", $pluginsDir)
    Check ($r.Code -ne 0 -and (Test-Path -LiteralPath $keepFile) -and (Test-Path -LiteralPath $nestedFile) -and (Test-Path -LiteralPath $nestedJunction)) "install_plugin uninstall rejects nested reparse point"

    $r = Invoke-AuditScript $installScript @("-Uninstall", "-PackagePath", "audittool", "-PluginsDir", $pluginsDir)
    Check ($r.Code -eq 0 -and -not (Test-Path -LiteralPath (Join-Path $pluginsDir "audittool"))) "install_plugin uninstall removes plugin by id"
} finally {
    foreach ($junctionPath in $junctionPaths) {
        try {
            if ([System.IO.Directory]::Exists($junctionPath)) {
                $attrs = [System.IO.File]::GetAttributes($junctionPath)
                if (($attrs -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) {
                    [System.IO.Directory]::Delete($junctionPath, $false)
                }
            }
        } catch {}
    }
    if (Test-Path -LiteralPath $root) {
        Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
    }
}

if ($script:failures -gt 0) {
    Write-Host "=== Tooling script tests failed ($script:failures failure(s)) ==="
    exit 1
}
Write-Host "=== Tooling script tests passed ==="
exit 0
