#!/usr/bin/env bash
# Linux: generate makefiles into ../cache/build and build the headless targets (Server, Tests,
# Cooker; Release also cooks the asset pack). Needs GCC 13+ (or Clang 17+) and libcurl4-openssl-dev.
#   scripts/build.sh [debug|dev|release] [--run-tests]
set -euo pipefail
CODE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CACHE_DIR="${BQ_CACHE_DIR:-$CODE_DIR/../cache}"
CONFIG="${1:-debug}"
PREMAKE="$CODE_DIR/tools/premake/linux/premake5"
[[ -x "$PREMAKE" ]] || chmod +x "$PREMAKE"

cd "$CODE_DIR"
"$PREMAKE" --file=premake5.lua "--cache-dir=$CACHE_DIR" gmake
make -C "$CACHE_DIR/build" -j"$(nproc)" config="${CONFIG}_x64" Server Tests Cooker

cfg="$(tr '[:lower:]' '[:upper:]' <<< "${CONFIG:0:1}")${CONFIG:1}"
# Release reads assets from the pack (cache/packs/game.bqpak), as on Windows.
if [[ "$CONFIG" == "release" ]]; then
  "$CACHE_DIR/build/bin/${cfg}-x64/Cooker/Cooker"
fi

if [[ "${2:-}" == "--run-tests" ]]; then
  "$CACHE_DIR/build/bin/${cfg}-x64/Tests/Tests"
fi
