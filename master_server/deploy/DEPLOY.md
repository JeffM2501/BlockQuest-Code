# Deploying the BlockQuest Master Server to a Linux VPS

Game servers, backups, updates and what to watch: `code/docs/SERVER_OPERATIONS.md`.

This folder contains everything needed to deploy `master_server/` to a fresh **Ubuntu 24.04 LTS** VPS with automatic HTTPS (**Caddy**) and auto-restart (**`systemd`**).

## 1. Domain & DNS
1. An Ubuntu 24.04 machine with a public IPv4 address. It can run the game server too.
2. Add a DNS **A record** for `auth.yourdomain.com` with that address (and one for `play.yourdomain.com` if a game server runs there too). `nslookup auth.yourdomain.com` must show it before step 3: Caddy gets the certificate through it. One name can serve both: the Master Server uses TCP and the game UDP.
3. **Log in to it with an SSH key, and turn passwords off.** With passwords on, the whole internet guesses at them, `root`'s included, from the first hour. When `ssh YOU@YOUR_VPS_IP` gets in without asking for the server's password (YOU can use `sudo`):

   ```powershell
   ssh -t YOU@YOUR_VPS_IP "printf 'PasswordAuthentication no\nPermitRootLogin no\n' | sudo tee /etc/ssh/sshd_config.d/00-keys-only.conf && sudo sshd -t && sudo systemctl reload ssh"
   ```

   Leave that window open until a second one has logged in. The file's name matters: the first file that sets something wins, and hosting providers often turn passwords on in `50-cloud-init.conf`.
4. Turn on two-step sign-in at the company your domain name comes from: whoever has the name has the sign-ins.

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
From your PC (PowerShell), in the folder that holds `code`:

```powershell
git -C code -c core.autocrlf=false archive -o ..\bq-master.tar HEAD:master_server
scp bq-master.tar YOU@YOUR_VPS_IP:
ssh -t YOU@YOUR_VPS_IP "sudo mkdir -p /opt/bq-master && sudo tar -xf bq-master.tar -C /opt/bq-master"
```

The archive holds the committed files only, so your own `master.db` and `.env` can't get onto the server.

Then run the setup script on the server, with your real domain:

```bash
sudo bash /opt/bq-master/deploy/setup_vps.sh auth.yourdomain.com --game-server
```

- `--game-server` also opens UDP 27015. Leave it out if no game server runs on this machine.
- It looks first, and stops without changing anything if ports 80, 443 or 8080 are taken, if Caddy already
  serves another site, or if turning the firewall on would cut off something that runs there. It says what to do.
- SSH stays open on the port it really uses.
- The program belongs to `root`, its database is in `/var/lib/bq-master`, and the service can write only there.
- It turns on automatic updates for Ubuntu's security fixes and Caddy, and lets the machine restart at 05:00 when an update needs it (`/etc/apt/apt.conf.d/52blockquest`). The game server saves first.
- A firewall at your hosting provider is separate: open 80/tcp, 443/tcp and 27015/udp there too.

## 4. Add Your OAuth Secrets
```bash
sudo nano /opt/bq-master/.env
```
Fill in `GOOGLE_CLIENT_ID`, `GOOGLE_CLIENT_SECRET`, `GITHUB_CLIENT_ID`, `GITHUB_CLIENT_SECRET`, `DISCORD_CLIENT_ID`, `DISCORD_CLIENT_SECRET` (leave a pair blank to hide that provider), save (`Ctrl+O`, `Enter`, `Ctrl+X`), then restart:

```bash
sudo systemctl restart bq-master
```

## 5. Approve Your Game Server
Shown in `code/docs/SERVER_OPERATIONS.md`, section 3: one command makes the key and puts it where the game server reads it.

## 6. Smoke Test
From your PC:
```powershell
curl https://auth.yourdomain.com/health
curl https://auth.yourdomain.com/auth/providers
curl https://auth.yourdomain.com/servers
```

## 7. Backups
`code/docs/SERVER_OPERATIONS.md`, section 5: one script for the Master Server and the game world.
