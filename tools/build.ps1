#requires -Version 5.1
param(
    [switch]$RunLive
)
$ErrorActionPreference = "Stop"

$RepoRoot  = Split-Path -Parent $PSScriptRoot
$NativeSrc = Join-Path $RepoRoot "native"
$NativeOut = Join-Path $RepoRoot "build\native"
$AppDir    = Join-Path $RepoRoot "sailfin\app"
$BinDir    = Join-Path $RepoRoot "build\bin"

# 1. Locate VS / MSVC / CMake / Ninja
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsRoot = (& $vswhere -latest -products * -property installationPath | Select-Object -First 1).Trim()
if (-not $vsRoot) { throw "Visual Studio / Build Tools not found via vswhere." }

$vcvars   = Join-Path $vsRoot "VC\Auxiliary\Build\vcvars64.bat"
$cmakeBin = Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
$ctestExe = Join-Path $cmakeBin "ctest.exe"
$ninjaBin = Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
$llvmBin  = "C:\Program Files\LLVM\bin"
$sfnExe   = Join-Path $env:LOCALAPPDATA "sailfin\bin\sfn.exe"
if (-not (Test-Path $sfnExe)) {
    $cmd = Get-Command sfn -ErrorAction SilentlyContinue
    if ($cmd) { $sfnExe = $cmd.Source } else { throw "sfn.exe not found." }
}

Write-Host "[1/4] Importing MSVC x64 environment from $vsRoot..."
$envDump = cmd.exe /c "call `"$vcvars`" >nul && set"
foreach ($line in $envDump) {
    $idx = $line.IndexOf('=')
    if ($idx -gt 0) {
        $name = $line.Substring(0, $idx)
        $val  = $line.Substring($idx + 1)
        Set-Item -Path "Env:$name" -Value $val
    }
}
$env:PATH = "$cmakeBin;$ninjaBin;$llvmBin;$($env:LOCALAPPDATA)\sailfin\bin;$env:PATH"

$clPath = (Get-Command cl.exe).Source
Write-Host "      cl.exe:   $clPath"
Write-Host "      sfn.exe:  $sfnExe ($(& $sfnExe --version))"

# 2. Configure & build native C++ DLL (wde_native.dll + wde_native.lib)
Write-Host "[2/4] Building native wde_native.dll (MSVC C++20 + D3D12 + DComp + DWrite + D3DX12)..."
New-Item -ItemType Directory -Path $NativeOut -Force | Out-Null
& cmake -S $NativeSrc -B $NativeOut -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=cl
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }
& cmake --build $NativeOut
if ($LASTEXITCODE -ne 0) { throw "Native build failed ($LASTEXITCODE)" }

Write-Host "[2.5/4] Running C++ hardening & ABI v8 test suite (ctest)..."
& $ctestExe --test-dir $NativeOut --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "C++ hardening tests failed ($LASTEXITCODE)" }

# 3. Build Sailfin M1-M5 host
Write-Host "[3/4] Building Sailfin Hiraeth host..."
New-Item -ItemType Directory -Path $BinDir -Force | Out-Null
Copy-Item (Join-Path $NativeOut "wde_native.dll") -Destination (Join-Path $BinDir "wde_native.dll") -Force
$outExe = Join-Path $BinDir "hiraeth.exe"
& $sfnExe build -p $AppDir -o $outExe
if ($LASTEXITCODE -ne 0) { throw "Sailfin build failed ($LASTEXITCODE)" }

# 4. Run automated self-test (or live desktop widgets with -RunLive)
if ($RunLive) {
    Write-Host "[4/4] Launching live transparent desktop widgets ($outExe)..."
    & $outExe
} else {
    Write-Host "[4/4] Running automated M1-M7 self-test ($outExe --self-test)..."
    & $outExe --self-test
}
$rc = $LASTEXITCODE
Write-Host "Exit code: $rc"
if ($rc -ne 0) { throw "Hiraeth exited with code $rc" }
