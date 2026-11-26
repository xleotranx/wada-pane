# Build Wada Snap for Windows using Clang (LLVM-MinGW) + Ninja + CMake
param(
    [ValidateSet("Debug", "Release")]
    [string]$Config = "Release",
    [switch]$Test
)

$ErrorActionPreference = "Stop"

$tc = "$env:LOCALAPPDATA\Programs\wada-toolchain"
if (Test-Path $tc) {
    $env:PATH = "$tc\llvm-mingw\bin;$tc\cmake\bin;$tc\bin;$env:PATH"
}

$buildDir = "build/win-$($Config.ToLower())"
cmake -S . -B $buildDir -G Ninja -DCMAKE_C_COMPILER=clang "-DCMAKE_BUILD_TYPE=$Config" -DWADA_BUILD_SNAP=ON -DWADA_BUILD_TESTS=ON
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build $buildDir --parallel
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Test) {
    ctest --test-dir $buildDir --output-on-failure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "Built: $buildDir\Wada Snap.exe"
