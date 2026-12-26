#!/bin/sh
# Mutated Markdown through the parser, layout and painter, built with sanitizers.
#   tests/fuzz.sh [rounds] [seed files...]
set -e
cd "$(dirname "$0")/.."
rounds=${1:-300}; [ $# -gt 0 ] && shift
[ $# -gt 0 ] || set -- README.md sample.md docs/ARCHITECTURE.md
cmake -S . -B out/fuzz -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=OFF \
  -DCMAKE_CXX_FLAGS="-O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined" -DCMAKE_C_FLAGS="-O1 -fsanitize=address" >/dev/null
cmake --build out/fuzz --target tests -j >/dev/null
export ASAN_OPTIONS=detect_leaks=0
out/fuzz/tests
out/fuzz/tests --fuzz "$rounds" "$@"
