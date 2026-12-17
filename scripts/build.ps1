# Configures, builds and tests OpenCiM in .\build. Extra arguments go to CMake.
$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "..")
cmake -S . -B build @args
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build build --config Release --parallel
if ($LASTEXITCODE) { exit $LASTEXITCODE }
ctest --test-dir build -C Release --output-on-failure
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Host "Done. Start it with .\build\Release\opencim.exe"
