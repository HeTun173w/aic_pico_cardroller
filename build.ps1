param([string]$SdkPath = $env:PICO_SDK_PATH)
$ErrorActionPreference = 'Stop'
if (-not $SdkPath -or -not (Test-Path -LiteralPath (Join-Path $SdkPath 'pico_sdk_init.cmake'))) {
    throw 'Set PICO_SDK_PATH or use -SdkPath to specify a Raspberry Pi Pico SDK checkout (tested source version: 2.2.0).'
}
$env:PICO_SDK_PATH = (Resolve-Path -LiteralPath $SdkPath).Path
$buildDir = Join-Path $PSScriptRoot 'build'
& cmake -G Ninja -S (Join-Path $PSScriptRoot 'firmware') -B $buildDir -DPICO_BOARD=pico -DPICO_PLATFORM=rp2040 -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }
& cmake --build $buildDir
if ($LASTEXITCODE -ne 0) { throw 'Firmware build failed.' }
$distDir = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Path $distDir -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $buildDir 'src/aic_pico.uf2') -Destination (Join-Path $distDir 'cardroller-rp2040.uf2')
Write-Output (Join-Path $distDir 'cardroller-rp2040.uf2')
