#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
cmake -S . -B build/gcc "$@" -DCMAKE_CXX_COMPILER=g++
cmake --build build/gcc --parallel "$(nproc)"
cmake --install build/gcc --prefix "${HOME:?}/.local"

if [[ ":${PATH:-}:" != *":$HOME/.local/bin:"* ]]; then
    cat <<'SHELL'
To use zai-cli in this shell, run:
  PATH="$HOME/.local/bin:$PATH"
  export PATH
SHELL
fi
