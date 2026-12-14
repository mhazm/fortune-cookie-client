# Setup Radio Nismara dari VPS Kosong

Panduan lengkap memasang fitur radio suara (Mumble + sidecar Ice + tracker server)
untuk Nismara Companion. Diasumsikan VPS masih kosong (Ubuntu/Debian baru).

Topologi yang dipakai:

```text
PC Driver (ETS2/ATS + NismaraTracker.dll + Nismara Companion)
   |  voice UDP 64738
   |  HTTPS API
   v
VPS Mumble (Murmur)                         VPS Tracker
  <IP_VPS_MUMBLE>:64738  <-- Ice 6502 --     Node tracker :3100 + Redis
                                              sidecar Ice :6503 (127.0.0.1)
```

Dua VPS berbeda. Driver tidak pernah menyentuh Ice.

---

## 0. Kebutuhan

| Komponen | Keterangan |
| :--- | :--- |
| VPS Mumble | 1 vCPU / 1-2 GB RAM cukup untuk puluhan user |
| VPS Tracker | tempat website/Coolify/tracker/Redis (4 vCPU / 8 GB saat ini) |
| MongoDB | Atlas (connection string dari pemilik project) |
| Domain | `companion.nismara.web.id` untuk API tracker |
| Python | 3.10+ untuk sidecar Ice |
| Node.js | 20/22 untuk tracker server |

Jangan menyimpan secret di repo. Semua nilai rahasia dimasukkan lewat `.env`
atau environment systemd.

---

## A. VPS Mumble (Murmur)

### A.1 Install

```bash
sudo apt update && sudo apt upgrade -y
sudo apt install -y mumble-server ufw
```

### A.2 Konfigurasi `/etc/mumble-server.ini`

Edit file tersebut (di distro lain bisa `/etc/murmur.ini`):

```ini
# Port publik
port=64738

# Nama server
registerName=CB Radio Nismara Transport

# Kapasitas (default 100)
users=300

# Bandwidth per user (bit/detik). Default 72000; 54000 membuat audio cepat terbatas.
bandwidth=128000

# Password server (opsional tetapi disarankan)
password=<server-password>

# Teks sambutan
welcometext=<br />Selamat datang di radio <b>Nismara Transport</b>.

# Ice admin (dipakai sidecar)
ice="tcp -h 0.0.0.0 -p 6502"
icesecretwrite=<secret-ice-acak-panjang>
```

Catatan:

- `ice="tcp -h 127.0.0.1 ..."` lebih aman, tetapi sidecar berada di VPS lain.
  Karena itu bind ke `0.0.0.0` dan **batasi port 6502 dengan firewall**.
- `icesecretwrite` wajib kuat: `openssl rand -hex 32`.

Restart:

```bash
sudo systemctl enable --now mumble-server
sudo systemctl restart mumble-server
sudo systemctl status mumble-server
```

### A.3 Firewall

Di VPS Mumble:

```bash
sudo ufw allow 64738/tcp
sudo ufw allow 64738/udp
# Ice hanya dari IP VPS Tracker
sudo ufw allow from <IP_VPS_TRACKER> to any port 6502 proto tcp
sudo ufw enable
```

Jangan buka 6502 ke publik. Ice berbicara plaintext dan membawa secret header.

### A.4 Channel

Masuk dengan client Mumble resmi sebagai SuperUser (password di set lewat
`mumble-server -ini /etc/mumble-server.ini -supw <password>`), lalu buat:

```text
Root
├── Global
└── Convoy
```

Atau buat lewat Ice (sidecar/admin helper) dengan `server.addChannel("Global", 0)`.

---

## B. VPS Tracker

### B.1 Paket dasar

```bash
sudo apt update && sudo apt upgrade -y
sudo apt install -y git curl build-essential redis-server ufw \
  python3 python3-venv python3-dev \
  python3-zeroc-ice zeroc-ice-compilers zeroc-ice-slice
```

Install Node.js 22 (NodeSource):

```bash
curl -fsSL https://deb.nodesource.com/setup_22.x | sudo -E bash -
sudo apt install -y nodejs
node -v && npm -v
```

PM2:

```bash
sudo npm install -g pm2
```

Redis lokal:

```bash
sudo systemctl enable --now redis-server
redis-cli ping   # PONG
```

### B.2 Clone dan dependensi Node

```bash
mkdir -p ~/apps && cd ~/apps
git clone <URL_REPO_TRACKER> nismara-tracker-server
cd nismara-tracker-server
npm ci
```

### B.3 `.env` tracker server

Buat `.env` (jangan commit):

```env
PORT=3100
MONGO_URI=mongodb+srv://.../nismara_db?retryWrites=true&w=majority
REDIS_URL=redis://127.0.0.1:6379

DISCORD_CLIENT_ID=...
DISCORD_CLIENT_SECRET=...
DISCORD_BOT_SECRET=...
DISCORD_REDIRECT_URI=https://companion.nismara.web.id/auth/discord/callback

WEB_URL=https://transport.nismara.web.id
NISMARA_SECRET_API=...
NISMARA_GUILD_ID=863959415702028318
PUBLIC_SERVER_URL=https://companion.nismara.web.id

R2_ACCOUNT_ID=...
R2_ACCESS_KEY_ID=...
R2_SECRET_ACCESS_KEY=...
R2_ROUTES_BUCKET=nismara-routes
R2_ROUTES_PUBLIC_URL=https://routes.nismara.web.id

# Mumble
MUMBLE_ICE_HOST=<IP_VPS_MUMBLE>
MUMBLE_ICE_PORT=6502
MUMBLE_ICE_SECRET=<secret-ice-sama-dengan-murmur>
MUMBLE_SERVER_ADDRESS=<IP_VPS_MUMBLE>
MUMBLE_SERVER_PORT=64738
MUMBLE_SERVER_PASSWORD=<server-password-mumble>

# Sidecar radio
RADIO_ADMIN_PORT=6503
RADIO_ADMIN_SECRET=<openssl rand -hex 32>
RADIO_MOD_ROLES=admin,manager,owner,superadmin,moderator
```

`RADIO_ADMIN_SECRET` harus sama dengan yang dipakai sidecar.

### B.4 Sidecar Ice

```bash
cd ~/apps/nismara-tracker-server/scripts/radio-ice

# Ice dari apt + venv yang bisa melihat paket sistem
python3 -m venv --system-site-packages .venv
.venv/bin/pip install -r requirements.txt

# Generate stub (keluarkan banyak warning dokumentasi; abaikan)
.venv/bin/slice2py Murmur.ice

# Uji import
.venv/bin/python -c "import Ice, Murmur; print('Ice', Ice.stringVersion())"
```

`Murmur.ice` disalin dari source Mumble 1.3.4 dan harus cocok dengan versi
server Mumble. Kalau server di-upgrade, ambil ulang file ini.

### B.5 Service sidecar (systemd)

`/etc/systemd/system/nismara-radio-ice.service`:

```ini
[Unit]
Description=Nismara Radio Ice Sidecar
After=network.target

[Service]
WorkingDirectory=/home/<user>/apps/nismara-tracker-server/scripts/radio-ice
Environment=MUMBLE_ICE_HOST=<IP_VPS_MUMBLE>
Environment=MUMBLE_ICE_PORT=6502
Environment=MUMBLE_ICE_SECRET=<secret-ice>
Environment=RADIO_ADMIN_PORT=6503
Environment=RADIO_ADMIN_SECRET=<secret-yang-sama-dengan-tracker>
Environment=RADIO_CHANNELS=Global,Convoy
ExecStart=/home/<user>/apps/nismara-tracker-server/scripts/radio-ice/.venv/bin/python radio_admin.py
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
```

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now nismara-radio-ice
curl http://127.0.0.1:6503/health
```

Yang diharapkan: `{"ok":true,"users":...}`.

### B.6 Tracker server via PM2

```bash
cd ~/apps/nismara-tracker-server
pm2 start server.js --name nismara-tracker-server
pm2 save
pm2 startup   # jalankan perintah yang dicetak
pm2 logs nismara-tracker-server
```

### B.7 Reverse proxy (Nginx) + TLS

```nginx
server {
    listen 80;
    server_name companion.nismara.web.id;

    location / {
        proxy_pass http://127.0.0.1:3100;
        proxy_http_version 1.1;
        proxy_set_header Host $host;
        proxy_set_header X-Real-IP $remote_addr;
        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
        proxy_set_header X-Forwarded-Proto $scheme;
    }
}
```

```bash
sudo apt install -y nginx certbot python3-certbot-nginx
sudo ln -s /etc/nginx/sites-available/companion /etc/nginx/sites-enabled/
sudo nginx -t && sudo systemctl reload nginx
sudo certbot --nginx -d companion.nismara.web.id
```

Cloudflare boleh dipakai, tetapi `cf-connecting-ip` harus tetap sampai ke
Node (kode sudah membacanya).

### B.8 Verifikasi

```bash
curl http://127.0.0.1:6503/health            # sidecar
curl -s -o /dev/null -w "%{http_code}\n" https://companion.nismara.web.id/api/tracker/me
# 401 = server hidup dan endpoint terproteksi
```

Uji end-to-end lewat Nismara Companion:

1. Login driver di Companion.
2. Masuk cabin di game.
3. Buka app Radio, nyalakan, pilih channel, tahan PTT.

---

## C. Client (PC Driver)

1. Pasang Nismara Companion.
2. Login Discord di Companion.
3. Pastikan `NismaraTracker.dll` ada di `bin/win_x64/plugins` game (Companion bisa meng-install/kopinya).
4. Masuk game, buka Companion Phone (F11), app Radio.
5. Atur PTT di kartu Push-to-Talk jika perlu.

---

## D. Troubleshooting

| Gejala | Penyebab | Perbaikan |
| :--- | :--- | :--- |
| `fatal error: Python.h: No such file` saat pip | Header Python belum ada | `sudo apt install python3-dev` |
| `No module named Ice` di sidecar | Ice tidak terlihat oleh venv | Buat venv dengan `--system-site-packages`, atau install `zeroc-ice` |
| `unauthorized` dari `/radio/token` | `RADIO_ADMIN_SECRET` tracker dan sidecar berbeda | Samakan, restart sidecar, `pm2 reload` |
| Sidecar health 500 | Ice tidak bisa konek | Cek IP/port, firewall 6502, secret Ice |
| Radio tersambung tapi tanpa suara | Device audio salah / PTT tidak aktif | Pilih mic/speaker di app Radio, tahan PTT, cek `[RADIO]` log |
| Banyak driver gagal login Mumble | `max_users` penuh | Naikkan `users` di `mumble-server.ini` |
| Suara putus-putus | Bandwidth kecil / jaringan | Naikkan `bandwidth`, cek paket loss |
| `[RADIO] Token radio tidak tersedia` | Tracker/HMAC/token driver | Pastikan Companion login dan server ter-deploy |

---

## E. Prosedur update

```bash
cd ~/apps/nismara-tracker-server
git pull
npm ci
# hanya jika Murmur.ice berubah:
cd scripts/radio-ice && .venv/bin/slice2py Murmur.ice && cd ../..
pm2 reload nismara-tracker-server
sudo systemctl restart nismara-radio-ice
```

Cek log:

```bash
pm2 logs nismara-tracker-server --lines 50
sudo journalctl -u nismara-radio-ice -n 50
```
