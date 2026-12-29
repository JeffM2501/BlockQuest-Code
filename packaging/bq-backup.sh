#!/usr/bin/env bash
# Backs up the game world and the Master Server, whichever this machine has, while they run.
#   sudo bash /opt/blockquest/bq-backup.sh [DIR]      default: /var/backups/blockquest
#   sudo bash /opt/blockquest/bq-backup.sh --for USER    also packs it into ~USER/bq-backup.tar.gz, for USER alone:
#                                                        scripts/get_backup.ps1 fetches that to a PC
# Makes DIR/DATE_TIME/, readable by root only (it holds secrets), and deletes its own older than a week.
# Restoring: docs/SERVER_OPERATIONS.md in the source code. Needs: sudo apt install sqlite3
set -euo pipefail
umask 077
FOR=""
if [[ "${1:-}" == --for ]]; then
    FOR="${2:-}"; shift 2 || true
    [[ -n "$FOR" ]] && id "$FOR" >/dev/null 2>&1 || { echo "--for needs a user of this machine" >&2; exit 2; }
fi
ROOT="${1:-/var/backups/blockquest}"
WORLD="${BQ_WORLD:-/var/lib/blockquest/world}"
MASTER="${BQ_MASTER:-/opt/bq-master}"
MASTER_DB="${BQ_MASTER_DB:-/var/lib/bq-master/master.db}"
[[ -f "$MASTER_DB" ]] || MASTER_DB="$MASTER/master.db" # where it was before 0.17.2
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
if [[ -f "$MASTER_DB" ]]; then
    mkdir "$PART/master"
    copy_db "$MASTER_DB" "$PART/master/master.db"
    cp -a "$MASTER/.env" "$PART/master/"
    FOUND=1
fi
[[ $FOUND == 1 ]] || { echo "Nothing to back up: no $WORLD/game.db and no $MASTER_DB" >&2; exit 1; }
mv "$PART" "$ROOT/$NAME"
find "$ROOT" -mindepth 1 -maxdepth 1 -type d -name '20??-??-??_??????' -mtime +7 -exec rm -rf {} +
echo "$ROOT/$NAME"
if [[ -n "$FOR" ]]; then
    # Written by the user themself, so that nothing in their folder can lead root astray.
    OUT="$(getent passwd "$FOR" | cut -d: -f6)/bq-backup.tar.gz"
    tar -C "$ROOT" --owner=0 --group=0 -cz "$NAME" | sudo -u "$FOR" sh -c 'umask 077; rm -f "$1"; cat > "$1"' sh "$OUT"
    echo "$OUT"
fi
