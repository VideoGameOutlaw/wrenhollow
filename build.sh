#!/bin/sh
# Builds Wrenhollow and runs the tests.
#   ./build.sh            release build + tests
#   ./build.sh asan       AddressSanitizer + UndefinedBehaviorSanitizer
#   ./build.sh tsan       ThreadSanitizer
# BUILD_DIR overrides the build directory (default: ./out/<mode>).
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mode=${1:-release}
case "$mode" in
  release) flags="-DCMAKE_BUILD_TYPE=Release"; scale=1 ;;
  asan)    flags="-DCMAKE_BUILD_TYPE=RelWithDebInfo -DWH_SANITIZE=ON"; scale=0.1 ;;
  tsan)    flags="-DCMAKE_BUILD_TYPE=RelWithDebInfo -DWH_TSAN=ON"; scale=0.1 ;;
  *) echo "usage: $0 [release|asan|tsan]" >&2; exit 2 ;;
esac
dir=${BUILD_DIR:-$here/out/$mode}
jobs=${JOBS:-4}
# shellcheck disable=SC2086
cmake -S "$here" -B "$dir" $flags >/dev/null
cmake --build "$dir" -j "$jobs"
WH_TEST_SCALE=${WH_TEST_SCALE:-$scale} ctest --test-dir "$dir" --output-on-failure -j 2
