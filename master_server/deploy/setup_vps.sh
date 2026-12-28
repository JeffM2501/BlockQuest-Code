#!/usr/bin/env bash
# Sets up the BlockQuest Master Server on Ubuntu 24.04: Python, Caddy (HTTPS), the firewall, the service.
# DEPLOY.md says how the files get to /opt/bq-master. Then, on the server:
#   sudo bash /opt/bq-master/deploy/setup_vps.sh auth.yourdomain.com [--game-server] [--no-firewall]
# --game-server   also opens UDP 27015, for a game server on this machine
# --no-firewall   leaves the firewall alone: open 80/tcp and 443/tcp yourself
# It checks first and stops before changing anything if something else on the machine would be in the way.
# Running it again is safe: .env and master.db stay.
set -euo pipefail

DOMAIN="" GAME=0 FIREWALL=1
for arg in "$@"; do
    case "$arg" in
        --game-server) GAME=1 ;;
        --no-firewall) FIREWALL=0 ;;
        -*) echo "unknown option: $arg" >&2; exit 2 ;;
        *) DOMAIN="$arg" ;;
    esac
done
if [[ ! "$DOMAIN" =~ ^[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)+$ ]]; then
    echo "Usage: sudo bash $0 <domain> [--game-server] [--no-firewall]   (example: auth.yourdomain.com)" >&2
    exit 2
fi
[[ $EUID == 0 ]] || { echo "Run it with sudo." >&2; exit 1; }

APP_DIR="/opt/bq-master"
SERVICE_USER="bqmaster"
CADDYFILE="/etc/caddy/Caddyfile"
stop() { echo "Nothing was changed. $*" >&2; exit 1; }

echo "==> Checking the machine..."
[[ -f "$APP_DIR/.env.example" && -f "$APP_DIR/main.py" ]] || stop "$APP_DIR is incomplete: copy the files as DEPLOY.md, step 3 says."

# Another web server, or something else where the Master Server listens?
listeners="$(ss -Hltnp)"
for port in 80 443 8080; do
    other="$(awk -v p=":$port" 'substr($4, length($4) - length(p) + 1) == p' <<<"$listeners" | grep -vE '"(caddy|uvicorn)"' || true)"
    [[ -z "$other" ]] || stop "Port $port is already in use: $other"
done

# A Caddyfile that serves something else is not ours to replace.
if [[ -s "$CADDYFILE" ]] && ! grep -qF "$DOMAIN" "$CADDYFILE" && ! grep -q "^# The Caddyfile is an easy way" "$CADDYFILE"; then
    stop "$CADDYFILE already serves something else. Add these lines to it, then run this again:
$(sed "s|auth.yourdomain.com|${DOMAIN}|g" "$APP_DIR/deploy/Caddyfile")"
fi

# SSH may listen on another port than 22: keep the way in open.
ssh_ports="$( { sshd -T 2>/dev/null || /usr/sbin/sshd -T 2>/dev/null || true; } | awk '$1 == "port" { print $2 }')"
ssh_ports="$(printf '%s\n' ${ssh_ports:-22} $(awk '{ print $4 }' <<<"${SSH_CONNECTION:-}") | sort -un)"

# Turning the firewall on would cut off whatever else the machine serves.
if [[ $FIREWALL == 1 ]] && ! ufw status 2>/dev/null | grep -q "^Status: active"; then
    allowed=" 80 443 8080 $(tr '\n' ' ' <<<"$ssh_ports") "
    while read -r address; do
        port="${address##*:}"
        [[ -z "$address" || "$address" =~ ^(127\.|\[::1\]|\[::ffff:127\.) || "$allowed" == *" $port "* ]] && continue
        ufw show added 2>/dev/null | grep -qE "allow $port(/tcp)?( |$)" && continue
        stop "The firewall is off, and something answers on port $port. Turning it on would cut that off.
Allow it first (sudo ufw allow $port/tcp), or use --no-firewall."
    done < <(awk '{ print $4 }' <<<"$listeners")
fi

echo "==> Installing Python, SQLite and ufw..."
apt-get update -y
apt-get install -y python3 python3-venv sqlite3 ufw curl debian-keyring debian-archive-keyring apt-transport-https gpg

echo "==> Creating the user '$SERVICE_USER' (if missing)..."
id "$SERVICE_USER" &>/dev/null || useradd -r -m -s /usr/sbin/nologin "$SERVICE_USER"

if [[ $FIREWALL == 1 ]]; then
    echo "==> Firewall: SSH ($(tr '\n' ' ' <<<"$ssh_ports")), HTTP, HTTPS..."
    for port in $ssh_ports 80 443; do ufw allow "$port/tcp"; done
    if [[ $GAME == 1 ]]; then ufw allow 27015/udp; fi
    ufw --force enable
fi

echo "==> Installing Caddy (automatic HTTPS)..."
if ! command -v caddy &>/dev/null; then
    curl -1sLf 'https://dl.cloudsmith.io/public/caddy/stable/gpg.key' | gpg --batch --yes --dearmor -o /usr/share/keyrings/caddy-stable-archive-keyring.gpg
    curl -1sLf 'https://dl.cloudsmith.io/public/caddy/stable/debian.deb.txt' > /etc/apt/sources.list.d/caddy-stable.list
    chmod 644 /usr/share/keyrings/caddy-stable-archive-keyring.gpg /etc/apt/sources.list.d/caddy-stable.list
    apt-get update -y
    apt-get install -y caddy
fi

echo "==> Setting up Python in $APP_DIR/venv..."
chown -R "$SERVICE_USER:$SERVICE_USER" "$APP_DIR"
cd "$APP_DIR"
sudo -u "$SERVICE_USER" python3 -m venv "$APP_DIR/venv"
sudo -u "$SERVICE_USER" "$APP_DIR/venv/bin/pip" install -r "$APP_DIR/requirements.txt"

if [[ ! -f "$APP_DIR/.env" ]]; then
    echo "==> Creating $APP_DIR/.env (ALLOW_DEV_LOGIN=false)..."
    install -m 600 -o "$SERVICE_USER" -g "$SERVICE_USER" "$APP_DIR/.env.example" "$APP_DIR/.env"
    sed -i -e "s|^BASE_URL=.*|BASE_URL=https://${DOMAIN}|" \
        -e "s|^DB_PATH=.*|DB_PATH=${APP_DIR}/master.db|" \
        -e "s|^ALLOW_DEV_LOGIN=.*|ALLOW_DEV_LOGIN=false|" "$APP_DIR/.env"
fi
chown "$SERVICE_USER:$SERVICE_USER" "$APP_DIR/.env"
chmod 600 "$APP_DIR/.env"

echo "==> Installing the Caddyfile for $DOMAIN..."
if ! grep -qsF "$DOMAIN" "$CADDYFILE"; then
    sed "s|auth.yourdomain.com|${DOMAIN}|g" "$APP_DIR/deploy/Caddyfile" > "$CADDYFILE"
fi
systemctl enable caddy
systemctl reload caddy || systemctl restart caddy

echo "==> Installing the service bq-master..."
cp "$APP_DIR/deploy/bq-master.service" /etc/systemd/system/bq-master.service
systemctl daemon-reload
systemctl enable bq-master
systemctl restart bq-master

echo
echo "Setup complete. Next: DEPLOY.md, step 4 (the providers' secrets go into $APP_DIR/.env)."
echo "Check from anywhere:  curl https://${DOMAIN}/health"
echo "The log:              sudo journalctl -u bq-master -f"
