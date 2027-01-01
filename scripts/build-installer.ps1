# Build a local x64 VPMU setup from the working tree. Run with PowerShell 7.
# Example: pwsh -File scripts/build-installer.ps1 -AngleDir C:\deps\angle
# Requires Visual Studio C++ (x64 and Win32), CMake, Inno Setup 6.7+,
# a prepared VPMU Dynarmic checkout, and ANGLE with its notices.
# The first CMake configure downloads dependencies. No installation or publishing.
#requires -Version 7.0
[CmdletBinding()]
param(
    [string]$DynarmicDir,
    [string]$AngleDir,
    [string]$Iscc,
    [string]$OutputDir,
    [ValidateRange(1, 128)][int]$Jobs = 5
)

$ErrorActionPreference = 'Stop'
if (!$IsWindows) { throw 'The Windows installer requires Windows.' }
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build\installer'
if (!$OutputDir) { $OutputDir = $build }
$OutputDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)

function Find-BuildFolder($Candidates, $File, $Option) {
    foreach ($dir in $Candidates) {
        if ($dir -and (Test-Path -LiteralPath (Join-Path $dir $File) -PathType Leaf)) {
            return (Resolve-Path -LiteralPath $dir).Path
        }
    }
    throw "Missing $File. Specify $Option."
}

if (!$DynarmicDir) {
    $DynarmicDir = Find-BuildFolder @("$root\_deps\dynarmic", "$root\ext\dynarmic", "$root\..\dynarmic-vpmu") 'CMakeLists.txt' '-DynarmicDir'
}
$DynarmicDir = (Resolve-Path -LiteralPath $DynarmicDir).Path
if (!$AngleDir) {
    $settings = "$env:LOCALAPPDATA\Programs\VPMU\vpmu-setup.ini"
    $installed = if (Test-Path -LiteralPath $settings) {
        (Get-Content -LiteralPath $settings | Where-Object { $_ -match '^plugin=' } | Select-Object -First 1) -replace '^plugin=', ''
    }
    $AngleDir = Find-BuildFolder @("$root\_deps\angle", $installed) 'ANGLE-NOTICES.txt' '-AngleDir'
}
$angleFiles = 'libEGL.dll', 'libGLESv2.dll', 'ANGLE-NOTICES.txt'
foreach ($file in $angleFiles) {
    if (!(Test-Path -LiteralPath "$AngleDir\$file" -PathType Leaf)) { throw "Missing $AngleDir\$file" }
}
if (!$Iscc) {
    $Iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
    if (!$Iscc) {
        $dir = Find-BuildFolder @("$env:LOCALAPPDATA\Programs\Inno Setup 6", "${env:ProgramFiles(x86)}\Inno Setup 6", "$env:ProgramFiles\Inno Setup 6") 'ISCC.exe' '-Iscc'
        $Iscc = Join-Path $dir 'ISCC.exe'
    }
}
$Iscc = (Resolve-Path -LiteralPath $Iscc).Path
$cmake = (Get-Command cmake.exe).Source
function Invoke-CMakeBuild {
    & $cmake @args
    if ($LASTEXITCODE) { throw "CMake failed ($LASTEXITCODE) $args" }
}

# Same targets and package layout as .github/workflows/vpmu.yml, plus Spike 3.
Invoke-CMakeBuild -S $root -B "$build\plugin" -A x64 -DBUILD_STATIC=OFF -DPINMAME_VPMU=ON -DPINMAME_SPIKE2=ON `
    -DPINMAME_SPIKE3=ON -DPINMAME_CGC=ON -DPINMAME_SPOOKY=ON -DPINMAME_PROC=ON -DPINMAME_FAST=ON -DPINMAME_PB=ON `
    "-DSPIKE2_DYNARMIC_DIR=$DynarmicDir" "-DCGC_DYNARMIC_DIR=$DynarmicDir"
Invoke-CMakeBuild --build "$build\plugin" --config Release --parallel $Jobs --target vpmu_plugin
Invoke-CMakeBuild -S "$root\src\vpmu-app" -B "$build\app" -A x64 -DVPMU_ROMBUILD_TESTS=ON -DVPMU_APP_FAST=ON
Invoke-CMakeBuild --build "$build\app" --config Release --parallel $Jobs

$viewer = "$build\viewer-src"
New-Item -ItemType Directory -Force -Path $viewer, $OutputDir | Out-Null
@'
cmake_minimum_required(VERSION 3.20)
project(vpmu_view CXX)
add_executable(vpmu_view "${SRC}/spike2_lptest.cpp" "${SRC}/spike2_lpview.cpp" "${SRC}/vpmu_view.manifest")
target_compile_definitions(vpmu_view PRIVATE SPIKE2_LPTEST_VIEW _CRT_SECURE_NO_WARNINGS)
target_compile_features(vpmu_view PRIVATE cxx_std_20)
target_compile_options(vpmu_view PRIVATE /utf-8)
target_link_libraries(vpmu_view PRIVATE gdi32 winmm user32)
set_property(TARGET vpmu_view PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
'@ | Set-Content -LiteralPath "$viewer\CMakeLists.txt" -Encoding utf8NoBOM
Invoke-CMakeBuild -S $viewer -B "$build\viewer" -A x64 "-DSRC:PATH=$root\src\spike2"
Invoke-CMakeBuild --build "$build\viewer" --config Release --parallel $Jobs

# Inno includes everything in plugins\vpmu. Always stage a clean allowlist.
$stage = Join-Path $build ("stage-" + [guid]::NewGuid())
$plugin = "$stage\plugins\vpmu"
New-Item -ItemType Directory -Path $plugin, "$stage\scripts", "$stage\source" | Out-Null
try {
    $files = 'plugin.cfg', 'plugin-vpmu64.dll', 'vpmu64.dll', 'spooky_host.exe', 'proc_host.py',
             'ftd2xx.dll', 'ftd2xx32.dll', 'pinproc.pyd', 'pinproc.pyd.LICENSE.txt',
             'pinproc.cp314-win_amd64.pyd', 'pinproc.cp314-win_amd64.pyd.LICENSE.txt',
             'vpmu_fast_gd.dll', 'elf_host.exe'
    foreach ($file in $files) { Copy-Item -LiteralPath "$build\plugin\Release\$file" -Destination $plugin }
    # What starts an MPF game (Haggis Pinball's Fathom Revisited, HEXA Pinball's games)
    $mpf = Join-Path $plugin 'mpf'
    New-Item -ItemType Directory -Force -Path (Join-Path $mpf 'vpmu_fast_link') | Out-Null
    foreach ($file in 'vpmu_mpf.py', 'vpmu_mpf_bundle.py', 'vpmu_set_zip.py', 'vpmu_mpf_zip.dll') {
        Copy-Item -LiteralPath "$build\plugin\Release\mpf\$file" -Destination $mpf
    }
    foreach ($file in '__init__.py', 'protocol_vpmu.py') {
        Copy-Item -LiteralPath "$build\plugin\Release\mpf\vpmu_fast_link\$file" -Destination (Join-Path $mpf 'vpmu_fast_link')
    }
    foreach ($file in $angleFiles) { Copy-Item -LiteralPath "$AngleDir\$file" -Destination $plugin }
    Copy-Item -LiteralPath "$build\app\Release\VPMU.exe", "$build\viewer\Release\vpmu_view.exe" -Destination $stage
    Copy-Item -LiteralPath "$root\src\vpx-plugin\stubs\spike2.vbs", "$root\src\vpx-plugin\stubs\cgc.vbs" -Destination "$stage\scripts"
    Copy-Item -LiteralPath "$root\src\vpx-plugin" -Recurse -Destination "$stage\source"
    Copy-Item -LiteralPath "$root\README.md", "$root\LICENSE", "$root\THIRD_PARTY_NOTICES.md" -Destination $stage
    & $Iscc /Q "/DSrc=$stage" "/DOutputDir=$stage" "$root\installer\windows\VPMU.iss"
    if ($LASTEXITCODE) { throw "ISCC failed ($LASTEXITCODE)" }
    $setup = Get-ChildItem -LiteralPath $stage -Filter 'VPMU-*-windows-x64-setup.exe' -File
    if (@($setup).Count -ne 1 -or !$setup.Length) { throw 'Expected one setup executable.' }
    $result = Join-Path $OutputDir $setup.Name
    Copy-Item -LiteralPath $setup.FullName -Destination $result -Force
    Write-Host "Built $result ($($setup.Length) bytes)"
} finally {
    if ((Resolve-Path -LiteralPath $stage).Path -eq $stage -and (Split-Path $stage -Parent) -eq $build) {
        Remove-Item -LiteralPath $stage -Recurse -Force
    }
}
