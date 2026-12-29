#!/usr/bin/env bash
# Puts another release of the game server in place, as docs/SERVER_OPERATIONS.md installed it:
#   sudo bash bq-update.sh BlockQuest-Server-VERSION-linux.tar.gz [MINUTES]
# Backs up, tells the players that the server stops in MINUTES (default 10; 0: at once), waits until it has saved
# and stopped, swaps the program and the service files (your ExecStart stays), and starts it. If it doesn't
# start, the old one comes back. The one before stays in /opt/blockquest.old.
set -euo pipefail
ARCHIVE="${1:-}" MINUTES="${2:-10}"
APP=/opt/blockquest UNITS=/etc/systemd/system CONSOLE=/run/bq-game.console
stop() { echo "Nothing was changed. $*" >&2; exit 1; }
[[ $EUID == 0 ]] || stop "Run it with sudo."
[[ -f "$ARCHIVE" && "$MINUTES" =~ ^[0-9]+$ ]] || stop "Usage: sudo bash $0 BlockQuest-Server-VERSION-linux.tar.gz [MINUTES]"
[[ -f "$APP/Server" && -f "$UNITS/bq-game.service" ]] || stop "$APP or the bq-game service isn't there: SERVER_OPERATIONS.md, sections 2 and 3."
START="$(grep -m1 '^ExecStart=' "$UNITS/bq-game.service")" || stop "$UNITS/bq-game.service has no ExecStart."
[[ "$START" == "ExecStart=$APP/Server "* ]] || stop "The service doesn't run $APP/Server."
PORT="$(sed -nE 's/.* --port ([0-9]+).*/\1/p' <<<"$START")"

echo "==> Unpacking..."
rm -rf /opt/blockquest.new
mkdir /opt/blockquest.new
tar -xzf "$ARCHIVE" -C /opt/blockquest.new --strip-components=1 --no-same-owner || { rm -rf /opt/blockquest.new; stop "The archive is damaged."; }
for f in Server game.bqpak bq-game.service bq-game.socket bq-backup.sh; do
    [[ -f "/opt/blockquest.new/$f" ]] || { rm -rf /opt/blockquest.new; stop "The archive has no $f."; }
done

echo "==> Backing up..."
bash /opt/blockquest.new/bq-backup.sh

if systemctl is-active -q bq-game; then
    echo "==> Stopping the server$([[ $MINUTES == 0 ]] || echo " in $MINUTES minutes; the players are told")..."
    if [[ -p "$CONSOLE" ]]; then
        if [[ $MINUTES == 0 ]]; then echo shutdown > "$CONSOLE"; else echo "shutdown $MINUTES" > "$CONSOLE"; fi
        for ((i = 0; i < MINUTES * 60 + 90; i += 3)); do systemctl is-active -q bq-game || break; sleep 3; done
    fi
fi
systemctl stop bq-game.service bq-game.socket 2>/dev/null || true # it's saved, or it does so now

swap_in() { # a program's folder and a folder of service files
    mv "$1" "$APP"
    cp "$2/bq-game.service" "$2/bq-game.socket" "$UNITS/"
    systemctl daemon-reload
    systemctl start bq-game
}
runs() { # still up after ten seconds, and listening
    sleep 10
    systemctl is-active -q bq-game && [[ "$(systemctl show bq-game -p NRestarts --value)" == 0 ]] &&
        { [[ -z "$PORT" ]] || ss -Huln "sport = :$PORT" | grep -q .; }
}
echo "==> Starting the new one..."
KEEP="$(mktemp -d)"
cp "$UNITS/bq-game.service" "$UNITS/bq-game.socket" "$KEEP/"
rm -rf /opt/blockquest.old
mv "$APP" /opt/blockquest.old
cp -r /opt/blockquest.new "$KEEP/new"
awk -v start="$START" '/^ExecStart=/ { print start; next } { print }' "$KEEP/new/bq-game.service" > "$KEEP/new/unit"
mv "$KEEP/new/unit" "$KEEP/new/bq-game.service"
if swap_in /opt/blockquest.new "$KEEP/new" && runs; then
    rm -rf "$KEEP"
    echo "Done: the server runs. The one before is in /opt/blockquest.old."
    exit 0
fi
journalctl -u bq-game -n 30 --no-pager >&2 || true
echo "The new server didn't start (its log is above): putting the old one back." >&2
systemctl stop bq-game.service bq-game.socket 2>/dev/null || true
systemctl reset-failed bq-game 2>/dev/null || true
rm -rf /opt/blockquest.failed
mv "$APP" /opt/blockquest.failed
if swap_in /opt/blockquest.old "$KEEP" && runs; then echo "The old server runs again." >&2; else echo "THE OLD SERVER DOESN'T RUN EITHER: journalctl -u bq-game" >&2; fi
exit 1
