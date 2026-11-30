#!/usr/bin/env bash
# Linux: generate makefiles into ../cache/build and build the headless targets (Server, Tests).
#   scripts/build.sh [debug|dev|release] [--run-tests]
set -euo pipefail
CODE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CACHE_DIR="${BQ_CACHE_DIR:-$CODE_DIR/../cache}"
CONFIG="${1:-debug}"
PREMAKE="$CODE_DIR/tools/premake/linux/premake5"
chmod +x "$PREMAKE"

cd "$CODE_DIR"
"$PREMAKE" --file=premake5.lua "--cache-dir=$CACHE_DIR" gmake
make -C "$CACHE_DIR/build" -j"$(nproc)" config="${CONFIG}_x64" Server Tests

if [[ "${2:-}" == "--run-tests" ]]; then
  cfg="$(tr '[:lower:]' '[:upper:]' <<< "${CONFIG:0:1}")${CONFIG:1}"
  "$CACHE_DIR/build/bin/${cfg}-x64/Tests/Tests"
fi
