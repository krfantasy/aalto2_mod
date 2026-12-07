#!/bin/sh
# The full test suite of aalto2mod: build everything, make sure the build is not stale,
# run the C++ unit tests, then the Python integration tests against the pristine and
# patched bundles.
set -e
cd "$(dirname "$0")/.."
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build

# /usr/bin/make compares whole seconds: an edit made in the second of the previous build
# can be skipped, and the suite would then pass against a stale binary. So the build is
# not trusted by itself. Each of the three outputs must be newer than every source it is
# built from; when one is older, the tree is cleaned and built again, and an output that
# is still stale then fails the suite.
OUTPUTS="build/libaalto2mod.dylib build/harness/aalto2_harness build/mod/tests/aalto2mod_tests"

# The sources that are newer than the file $1, one per line. The outputs are built from
# everything under mod/ and harness/, from the C files of tools/ and from the top-level
# CMakeLists.txt; Finder's .DS_Store is not a source.
newer_sources() {
    /usr/bin/find mod harness -type f ! -name '.DS_Store' -newer "$1"
    /usr/bin/find tools -maxdepth 1 -type f -name '*.c' -newer "$1"
    /usr/bin/find CMakeLists.txt -newer "$1"
}

# Fails, naming each, when an output is missing or older than a source.
check_fresh() {
    stale=0
    for out in $OUTPUTS; do
        if [ ! -f "$out" ]; then
            echo "stale: $out was not built" >&2
            stale=1
            continue
        fi
        newer=$(newer_sources "$out")
        if [ -n "$newer" ]; then
            echo "stale: $out is older than these sources:" >&2
            printf '    %s\n' $newer >&2
            stale=1
        fi
    done
    return $stale
}

if ! check_fresh; then
    echo "cleaning the build tree and building again" >&2
    cmake --build build --target clean
    cmake --build build
    if ! check_fresh; then
        echo "still stale after a clean build: a source is dated in the future, or its clock is.
Touch that source, or build again, before trusting this suite." >&2
        exit 1
    fi
fi

build/mod/tests/aalto2mod_tests
python3 -m unittest discover -s tools -p "test_*.py"
