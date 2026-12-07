#!/bin/sh
# Builds everything and runs the full test suite: the step to take before an install,
# and after any change under mod/, harness/ or tools/.
#
#   1. configures and builds
#   2. rebuilds the pristine and the modded bundle under build/ from the dylib
#   3. builds the editor host of the VST3 SDK when the build tree has that target: it
#      is how the editor is looked at without Live (README.md, "The editor without Live")
#   4. runs tools/run_tests.sh: the build again with its freshness guard, the C++ unit
#      tests and the Python tests
#
# It stops at the first failure and exits with a non-zero status.
set -e
cd "$(dirname "$0")/.."

# The target exists when the tree was configured with the SDK's hosting examples
# switched on (-DSMTG_ENABLE_VST3_HOSTING_EXAMPLES=ON). Its absence is not a failure
# here. The suite's freshness guard may clean the tree, which removes the host's program
# too, so the target is built again after the suite; the second build does nothing when
# nothing was cleaned.
build_editor_host() {
    if cmake --build build --target help 2>/dev/null | grep -q '^\.\.\. editorhost$'; then
        cmake --build build --target editorhost
        echo "editor host: build/bin/Release/editorhost.app"
    fi
}

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
python3 tools/bundles.py
build_editor_host
tools/run_tests.sh
build_editor_host

echo
echo "Built and tested. The modded bundle is build/modded/Aalto 2.vst3."
echo "To install it: tools/install_mod.sh"
