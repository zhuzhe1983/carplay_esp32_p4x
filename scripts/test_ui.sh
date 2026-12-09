#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
cmake -S tests/ui -B artifacts/ui-build
cmake --build artifacts/ui-build -j 6
./artifacts/ui-build/render
cmake -S tests/ui -B artifacts/ui-corep4x-build -DCARPLAY_TEST_COREP4X=ON
cmake --build artifacts/ui-corep4x-build -j 6
./artifacts/ui-corep4x-build/render
