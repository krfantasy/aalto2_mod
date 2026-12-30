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
#   5. makes the bundles under build/ from the dylib again, and builds the editor host
#      again
#
# Step 5 is needed because of the suite's freshness guard: when it finds a stale output
# it cleans the tree and builds it anew, which removes the editor host's program and
# leaves build/modded made from the dylib that stood before. The Python tests make the
# bundle current again on their own; build/modded must not depend on their having run,
# and it is made again from the dylib and patcher sources as they stand.
#
# It stops at the first failure and exits with a non-zero status.
set -e
cd "$(dirname "$0")/.."

# The target exists when the tree was configured with the SDK's hosting examples
# switched on (-DSMTG_ENABLE_VST3_HOSTING_EXAMPLES=ON), and this script's configure step
# keeps that choice. Its absence is not a failure here. The target is built again after
# the suite; the second build does nothing when nothing was cleaned.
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
python3 tools/bundles.py
build_editor_host

echo
echo "Built and tested. The modded bundle is build/modded/Aalto 2 Modded.vst3."
echo "To install it in place of the vendor's bundle: tools/install_mod.sh"
echo "To install it beside it in ~/Library/Audio/Plug-Ins/VST3: tools/install.sh"
