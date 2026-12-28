#!/usr/bin/env bash
# Backs up the game world and the Master Server, whichever this machine has, while they run.
#   sudo bash /opt/blockquest/bq-backup.sh [DIR]      default: /var/backups/blockquest
# Makes DIR/DATE_TIME/, readable by root only (it holds secrets), and deletes its own older than a week.
# Restoring: docs/SERVER_OPERATIONS.md in the source code. Needs: sudo apt install sqlite3
set -euo pipefail
umask 077
ROOT="${1:-/var/backups/blockquest}"
WORLD="${BQ_WORLD:-/var/lib/blockquest/world}"
MASTER="${BQ_MASTER:-/opt/bq-master}"
command -v sqlite3 >/dev/null || { echo "sqlite3 is missing: sudo apt install sqlite3" >&2; exit 1; }

NAME="$(date +%Y-%m-%d_%H%M%S)"
PART="$ROOT/$NAME.part"
mkdir -p "$PART"
trap 'rm -rf "$PART"' EXIT # a backup that failed halfway leaves nothing that looks like one

copy_db() {
    sqlite3 "$1" ".timeout 10000" ".backup '$2'"
    [[ "$(sqlite3 "$2" 'PRAGMA integrity_check;')" == ok ]] || { echo "The copy of $1 is damaged." >&2; exit 1; }
}
FOUND=0
if [[ -f "$WORLD/game.db" ]]; then
    mkdir "$PART/world"
    copy_db "$WORLD/game.db" "$PART/world/game.db"
    for item in regions server_identity.key; do
        if [[ -e "$WORLD/$item" ]]; then cp -a "$WORLD/$item" "$PART/world/"; fi
    done
    FOUND=1
fi
if [[ -f "$MASTER/master.db" ]]; then
    mkdir "$PART/master"
    copy_db "$MASTER/master.db" "$PART/master/master.db"
    cp -a "$MASTER/.env" "$PART/master/"
    FOUND=1
fi
[[ $FOUND == 1 ]] || { echo "Nothing to back up: no $WORLD/game.db and no $MASTER/master.db" >&2; exit 1; }
mv "$PART" "$ROOT/$NAME"
find "$ROOT" -mindepth 1 -maxdepth 1 -type d -name '20??-??-??_??????' -mtime +7 -exec rm -rf {} +
echo "$ROOT/$NAME"
