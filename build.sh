#!/bin/sh
# Usage: ./build.sh [build-dir] [extra cmake --build arguments, e.g. --target test_bsp_header]
set -e
cd "$(dirname "$0")"
DIR="${1:-build/main}"; [ $# -gt 0 ] && shift
unix() { cygpath -u "$1" 2>/dev/null || echo "$1"; }
PATH="/c/gnuCompile/bin:$(unix "$(python -c 'import cmake;print(cmake.CMAKE_BIN_DIR)')"):$(unix "$(python -c 'import ninja;print(ninja.BIN_DIR)')"):$PATH"
export PATH
[ -f "$DIR/build.ninja" ] || cmake -S . -B "$DIR" -G Ninja -DCMAKE_C_COMPILER=gcc ${CMAKE_ARGS}
cmake --build "$DIR" "$@"
