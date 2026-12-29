#!/usr/bin/env bash
# Build the server's archive for Linux (docs/PACKAGING.md): BlockQuest-Server-VERSION-linux.tar.gz.
# scripts/package.ps1 -Linux runs this in WSL; it also works by itself on a Linux machine.
#   scripts/package.sh [--out DIR] [--pack game.bqpak] [--skip-tests]
# --out    where the archive goes (default ../releases/VERSION)
# --pack   use this pack, so that every package of a release holds the same one
# --wsl    build in ~/bqcache instead of ../cache, which Windows' build uses
set -euo pipefail
CODE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="" PACK="" TESTS=1
while [[ $# -gt 0 ]]; do
  case "$1" in
    --out) OUT="$2"; shift 2 ;;
    --pack) PACK="$2"; shift 2 ;;
    --skip-tests) TESTS=0; shift ;;
    --wsl) export BQ_CACHE_DIR="${BQ_CACHE_DIR:-$HOME/bqcache}"; shift ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
export BQ_CACHE_DIR="${BQ_CACHE_DIR:-$CODE_DIR/../cache}"
number() { sed -n "s/^#define BQ_VERSION_$1 \([0-9][0-9]*\).*/\1/p" "$CODE_DIR/src/shared/bq/core/Version.h"; }
VERSION="$(number MAJOR).$(number MINOR).$(number PATCH)"
OUT="${OUT:-$CODE_DIR/../releases/$VERSION}"
NAME="BlockQuest-Server-$VERSION-linux"

"$CODE_DIR/scripts/build.sh" release
PACK="${PACK:-$BQ_CACHE_DIR/packs/game.bqpak}"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
if [[ $TESTS == 1 ]]; then
  "$CODE_DIR/scripts/build.sh" dev
  export WORK RUNNER="$BQ_CACHE_DIR/build/bin/Dev-x64/Tests/Tests"
  one() {
    mkdir -p "$WORK/t/$1"
    if ! TMPDIR="$WORK/t/$1" timeout 900 "$RUNNER" -sf="*$1" > "$WORK/t/$1.txt" 2>&1; then
      { echo "FAILED: $1"; grep -A4 -E "ERROR|FATAL" "$WORK/t/$1.txt" | head -20; } >&2
      return 1
    fi
  }
  export -f one
  echo "testing..."
  (cd "$CODE_DIR/src/tests" && ls test_*.cpp) | xargs -P6 -I{} bash -c 'one {}' || { echo "Tests failed: no package." >&2; exit 1; }
  echo "tests passed"
fi

DIR="$WORK/$NAME"
mkdir -p "$DIR"
install -m 755 "$BQ_CACHE_DIR/build/bin/Release-x64/Server/Server" "$DIR/Server"
install -m 644 "$PACK" "$DIR/game.bqpak"
for f in bq-game.service bq-game.socket bq-backup.sh bq-update.sh; do sed -e 's/\r$//' "$CODE_DIR/packaging/$f" > "$DIR/$f"; done
printf '{\n  "packs": ".",\n  "cache": "data"\n}\n' > "$DIR/bq.config.json"
sed -e "s/{version}/$VERSION/" -e 's/\r$//' "$CODE_DIR/packaging/README-server.txt" > "$DIR/README.txt"
python3 "$CODE_DIR/scripts/licences.py" server "$DIR/LICENSES.txt" --system linux
tar -C "$WORK" --owner=0 --group=0 -czf "$WORK/$NAME.tar.gz" "$NAME"

# Try it as someone who downloaded it: from the archive, in a folder with a space and accents.
TRY="$WORK/try é 冒"
mkdir -p "$TRY"
tar -C "$TRY" -xzf "$WORK/$NAME.tar.gz"
if ! (cd / && env -u BQ_CACHE_DIR -u BQ_ASSETS_DIR -u BQ_SERVER_SECRET timeout 90 "$TRY/$NAME/Server" --bind 127.0.0.1 --port 27392 --run-seconds 5 --no-console) > "$WORK/try.txt" 2>&1 ||
  grep -q "\] ERROR" "$WORK/try.txt" || ! grep -q "BlockQuest server $VERSION" "$WORK/try.txt" || [[ ! -d "$TRY/$NAME/data/server" ]]; then
  cat "$WORK/try.txt"
  echo "The packaged server didn't run." >&2
  exit 1
fi
echo "Tried the packaged Linux server: OK"
mkdir -p "$OUT"
cp "$WORK/$NAME.tar.gz" "$OUT/"
echo "$OUT/$NAME.tar.gz"
