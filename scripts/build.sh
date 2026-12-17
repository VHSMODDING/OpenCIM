#!/bin/sh
# Configures, builds and tests OpenCiM in ./build. Extra arguments go to CMake.
set -eu
cd "$(dirname "$0")/.."
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release "$@"
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
echo "Done. Start it with ./build/opencim"
