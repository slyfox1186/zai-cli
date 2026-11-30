#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
options=()
# Reuse the reference project's downloaded headers when building beside it.
shopt -s nullglob
for deps in ../openrouter-cli/build/release-*/_deps; do
    if [[ -f "$deps/cli11-src/include/CLI/CLI.hpp" && -f "$deps/nlohmann_json-src/include/nlohmann/json.hpp" ]]; then
        options=("-DCLI11_INCLUDE_DIR=$PWD/$deps/cli11-src/include" "-DJSON_INCLUDE_DIR=$PWD/$deps/nlohmann_json-src/include")
    fi
done
cmake -S . -B build/gcc "${options[@]}" "$@" -DCMAKE_CXX_COMPILER=g++
cmake --build build/gcc --parallel 1
