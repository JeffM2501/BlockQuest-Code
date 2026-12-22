# Deploying the BlockQuest Master Server to a Linux VPS

Game servers, backups, updates and what to watch: `code/docs/SERVER_OPERATIONS.md`.

This folder contains everything needed to deploy `master_server/` to a fresh **Ubuntu 24.04 LTS** VPS with automatic HTTPS (**Caddy**) and auto-restart (**`systemd`**).

## 1. Domain & DNS
1. Rent a small Ubuntu 24.04 VPS (1–2 GB RAM is plenty, ~\$5–\$6/mo).
2. Add a DNS **A record** pointing your subdomain (e.g. `auth.yourdomain.com`) to the VPS's public IPv4 address.

## 2. Create OAuth Apps
- **Google** (Google Cloud Console → APIs & Services → Credentials → Create OAuth 2.0 Client ID → Web application):
  - Authorized redirect URI: `https://auth.yourdomain.com/auth/google/callback`
- **GitHub** (GitHub → Settings → Developer Settings → OAuth Apps → New OAuth App):
  - Homepage URL: `https://auth.yourdomain.com`
  - Authorization callback URL: `https://auth.yourdomain.com/auth/github/callback`
- **Discord** (Discord Developer Portal → Applications → New Application → OAuth2):
  - Redirect: `https://auth.yourdomain.com/auth/discord/callback` (the game asks for the `identify` scope only)

Keep the **Client ID** and **Client Secret** for Step 4.

## 3. Copy Files to the VPS & Run Setup
From your PC (PowerShell), copy `code/master_server` to `/opt/bq-master`:

```powershell
ssh root@YOUR_VPS_IP "mkdir -p /opt/bq-master"
scp -r code\master_server\* root@YOUR_VPS_IP:/opt/bq-master/
```

Then SSH into the VPS and run the setup script with your real domain:

```bash
ssh root@YOUR_VPS_IP
sudo bash /opt/bq-master/deploy/setup_vps.sh auth.yourdomain.com
```

## 4. Add Your OAuth Secrets
```bash
sudo nano /opt/bq-master/.env
```
Fill in `GOOGLE_CLIENT_ID`, `GOOGLE_CLIENT_SECRET`, `GITHUB_CLIENT_ID`, `GITHUB_CLIENT_SECRET`, `DISCORD_CLIENT_ID`, `DISCORD_CLIENT_SECRET` (leave a pair blank to hide that provider), save (`Ctrl+O`, `Enter`, `Ctrl+X`), then restart:

```bash
sudo systemctl restart bq-master
```

## 5. Issue Your First Game Server Key
```bash
sudo -u bqmaster /opt/bq-master/venv/bin/python /opt/bq-master/manage_servers.py add --id srv_main --label "Official Server"
```
Save the printed `BQ_SERVER_SECRET=...` — only its SHA-256 hash is stored.

## 6. Smoke Test
From your PC:
```powershell
curl https://auth.yourdomain.com/health
curl https://auth.yourdomain.com/auth/providers
curl https://auth.yourdomain.com/servers
```

## 7. Daily SQLite Backup (Optional)
Run `sudo crontab -e` and add:
```cron
0 4 * * * sqlite3 /opt/bq-master/master.db ".backup /opt/bq-master/backup_$(date +\%Y\%m\%d).db"
```
