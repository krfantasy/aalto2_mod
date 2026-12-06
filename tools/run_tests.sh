#!/bin/sh
# The full test suite of aalto2mod: build everything, run the C++ unit tests, then
# the Python integration tests against the pristine and patched bundles.
set -e
cd "$(dirname "$0")/.."
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
build/mod/tests/aalto2mod_tests
python3 -m unittest discover -s tools -p "test_*.py"
