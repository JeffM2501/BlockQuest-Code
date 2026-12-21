#!/usr/bin/env bash
# Automated Ubuntu 24.04 setup script for the BlockQuest Master Server.
# Run on your VPS after copying the master_server folder to /opt/bq-master:
#   sudo bash /opt/bq-master/deploy/setup_vps.sh auth.yourdomain.com
set -euo pipefail

DOMAIN="${1:-}"
if [[ -z "$DOMAIN" ]]; then
    echo "Usage: sudo bash $0 <domain>   (example: auth.yourdomain.com)"
    exit 1
fi

APP_DIR="/opt/bq-master"
SERVICE_USER="bqmaster"

echo "==> Updating apt packages and installing Python, SQLite, and UFW..."
apt-get update -y
apt-get install -y python3 python3-venv python3-pip sqlite3 ufw curl debian-keyring debian-archive-keyring apt-transport-https gpg

echo "==> Creating dedicated user '$SERVICE_USER' (if missing)..."
if ! id "$SERVICE_USER" &>/dev/null; then
    useradd -m -s /bin/bash "$SERVICE_USER"
fi

echo "==> Configuring firewall (SSH, HTTP, HTTPS, and optional 27015/udp for a game server)..."
ufw allow 22/tcp
ufw allow 80/tcp
ufw allow 443/tcp
# Uncomment the line below if you also host a BlockQuest game server on this same VPS:
# ufw allow 27015/udp
ufw --force enable

echo "==> Installing Caddy (automatic HTTPS)..."
if ! command -v caddy &>/dev/null; then
    curl -1sLf 'https://dl.cloudsmith.io/public/caddy/stable/gpg.key' | gpg --dearmor -o /usr/share/keyrings/caddy-stable-archive-keyring.gpg
    curl -1sLf 'https://dl.cloudsmith.io/public/caddy/stable/debian.deb.txt' | tee /etc/apt/sources.list.d/caddy-stable.list >/dev/null
    apt-get update -y
    apt-get install -y caddy
fi

echo "==> Setting up Python virtual environment in $APP_DIR/venv..."
chown -R "$SERVICE_USER:$SERVICE_USER" "$APP_DIR"
sudo -u "$SERVICE_USER" python3 -m venv "$APP_DIR/venv"
sudo -u "$SERVICE_USER" "$APP_DIR/venv/bin/pip" install --upgrade pip
sudo -u "$SERVICE_USER" "$APP_DIR/venv/bin/pip" install -r "$APP_DIR/requirements.txt"

if [[ ! -f "$APP_DIR/.env" ]]; then
    echo "==> Creating $APP_DIR/.env (production defaults: ALLOW_DEV_LOGIN=false)..."
    cp "$APP_DIR/.env.example" "$APP_DIR/.env"
    sed -i "s|^BASE_URL=.*|BASE_URL=https://${DOMAIN}|" "$APP_DIR/.env"
    sed -i "s|^DB_PATH=.*|DB_PATH=${APP_DIR}/master.db|" "$APP_DIR/.env"
    sed -i "s|^ALLOW_DEV_LOGIN=.*|ALLOW_DEV_LOGIN=false|" "$APP_DIR/.env"
    chown "$SERVICE_USER:$SERVICE_USER" "$APP_DIR/.env"
    chmod 600 "$APP_DIR/.env"
fi

echo "==> Installing Caddyfile for $DOMAIN..."
sed "s|auth.yourdomain.com|${DOMAIN}|g" "$APP_DIR/deploy/Caddyfile" > /etc/caddy/Caddyfile
systemctl enable caddy
systemctl reload caddy || systemctl restart caddy

echo "==> Installing systemd service bq-master..."
cp "$APP_DIR/deploy/bq-master.service" /etc/systemd/system/bq-master.service
systemctl daemon-reload
systemctl enable --now bq-master

echo ""
echo "Setup complete!"
echo "Next steps:"
echo "  1. Edit $APP_DIR/.env and add your GOOGLE_CLIENT_ID / GOOGLE_CLIENT_SECRET and/or GITHUB_CLIENT_ID / GITHUB_CLIENT_SECRET."
echo "  2. Restart the service:  sudo systemctl restart bq-master"
echo "  3. Issue a game server key:"
echo "       sudo -u $SERVICE_USER $APP_DIR/venv/bin/python $APP_DIR/manage_servers.py add --id srv_main --label \"Official Server\""
echo "  4. Smoke test from anywhere:"
echo "       curl https://${DOMAIN}/health"
echo "       curl https://${DOMAIN}/auth/providers"
echo "       curl https://${DOMAIN}/servers"
echo "  5. Check live logs anytime:  sudo journalctl -u bq-master -f"
