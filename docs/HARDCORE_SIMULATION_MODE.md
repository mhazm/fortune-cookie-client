# Panduan Lengkap Hardcore Simulation Mode - Nismara Transport (ETS2 & ATS)

Dokumen ini merangkum cara kerja **Hardcore Simulation Mode** secara menyeluruh dari sisi **Client (`NismaraTracker.dll`)**, **Server (`nismara-tracker-server`)**, hingga **Website (`nismara-logistics`)**, mencakup seluruh kategori kendaraan: **Truck**, **Bus / Coaches (ETS2)**, dan **Car / Road Trip (ATS)**.

---

## 1. Alur Kerja (Lifecycle) Hardcore Simulation Mode

Hardcore Simulation Mode berjalan melalui **3 tahap validasi berantai** dengan mekanisme **one-way latch** (sekali gugur di tengah jalan, tidak bisa dipulihkan kembali walau game di-restart atau pengaturan dikembalikan sebelum finish):

```text
[1. Job Start di Dalam Game]
   |-- Scan config.cfg + config_local.cfg (profil aktif) + game.log.txt
   |-- Cek 9 Cvars (Truck) / 8 Cvars (Bus & Car) + Forbidden Mods
   |
   +-- Jika TIDAK lolos --> isHardcoreEligibleAtStart = false (gugur sejak awal)
   +-- Jika LOLOS --------> [2. Pemantauan Real-Time Selama Rute]
                               |-- Re-scan config.cfg + config_local.cfg + game.log.txt tiap 2 detik
                               |-- Anti-Teleport (Kamera 0) & Anti-Warp (Speedhack)
                               |-- Speed Cooldown Client & Server (20 dtk Race / 10 dtk Invalid)
                               |-- Rest Overdue, Speeding Rambu, Bus Satisfaction, & G-Force Comfort
                               |
                               +-- Jika melanggar di tengah rute --> hardcoreDisqualified = true
                               |                                     (Terkunci permanen di Vault & Server)
                               v
                            [3. Job Complete (Validasi Akhir di Server)]
                               |-- Fresh scan pengaturan akhir sebelum submit
                               |-- Cek syarat akhir + Anti-Repetitive 24 jam
                               +-- Hitung 5 Aspek Bintang + Hardcore Points (HP) + Bonus NC & XP
```

---

## 2. Pengelompokan 3 Kategori Kendaraan (ETS2 & ATS)

Server dan plugin mengelompokkan setiap pekerjaan ke dalam 3 kategori melalui `resolveJobCategory`:

| Kategori (`jobCategory`) | Game | Tipe Market (`marketType`) | Ciri Utama |
| :--- | :--- | :--- | :--- |
| **Truck** (`truck`) | **ETS2** & **ATS** | `Freight Market`, `Cargo Market`, `Quick Job`, `External Contracts`, `External Market` | Membawa trailer & kargo (`cargoMass > 0`). Memakai **9 Cvars** + wajib parkir manual. |
| **Bus / Coaches** (`coach`) | **ETS2** (DLC Coaches) | `Bus Company Job`, `Bus Tourist Job`, `Bus Quick Job` | Tanpa trailer (`cargoMass = 0`), membawa penumpang antar halte (`stops[]`), memantau **Kepuasan Penumpang**, **Ketepatan Waktu**, & **G-Force**. Memakai **8 Cvars**. |
| **Car / Road Trip** (`car`) | **ATS** (Road Trip) | `Dispatch Job`, `Car Quick Job` (atau `car_*`) | Mobil tanpa trailer (`cargoMass = 0`), memantau **Kenyamanan Berkendara (G-Force)** & **Kondisi Mobil/Paket in-game**. Memakai **8 Cvars**. |

---

## 3. Pengaturan Profil Game Wajib (Cvars)

Plugin membaca **3 sumber secara berurutan** agar selalu sinkron dengan menu Options maupun Developer Console:

1. `Documents\<Game>\config.cfg` (pengaturan global seperti `g_traffic`).
2. `Documents\<Game>\profiles\<HEX>\config_local.cfg` atau `steam_profiles\<HEX>\config_local.cfg` milik profil aktif terbaru (sumber live 8 cvar Gameplay saat keluar dari menu Options atau memuat ulang profil).
3. `Documents\<Game>\game.log.txt` (last 2 MB, untuk daftar mod yang di-mount pada profil aktif serta perintah Developer Console).

Pemindaian berjalan otomatis setiap **2 detik** (lewat perbandingan timestamp & ukuran file yang ringan) baik saat **menu / free roam** (agar perubahan pengaturan atau reload profil langsung berubah hijau sebelum mengambil job) maupun **selama perjalanan aktif** (mid-trip tamper guard), ditambah **1x pemindaian akhir sesaat sebelum selesai** (`delivered`).

| No | Pengaturan di Game | Cvar SCS | Syarat Wajib | Truck (ETS2 & ATS) | Bus / Coaches (ETS2) | Car / Road Trip (ATS) |
| :-: | :--- | :--- | :--- | :---: | :---: | :---: |
| 1 | Kepadatan Lalu Lintas AI | `g_traffic` | `>= 1.0` | Wajib | Wajib | Wajib |
| 2 | Simulasi Kelelahan (Fatigue) | `g_fatigue` | `== 1` | Wajib | Wajib | Wajib |
| 3 | Pelanggaran & Polisi | `g_police` | `== 1` | Wajib | Wajib | Wajib |
| 4 | Parkir Manual (Skilled) | `g_parking_difficulty` | `== 2` (Skilled) | Wajib | Wajib | Wajib |
| 5 | Kejadian Jalan (Road Events) | `g_road_events` | `>= 0.10` (min 10%) | Wajib | Wajib | Wajib |
| 6 | Peluang Hujan (Rain Prob) | `g_bad_weather_factor` / `g_rain_prob` | `>= 0.10` (min 10%) | Wajib | Wajib | Wajib |
| 7 | Konsumsi BBM Realistis | `g_fuel_simulation` | `== 1` | Wajib | Wajib | Wajib |
| 8 | Simulasi Rem Angin (Air Brake) | `g_hardcore_simulation` | `== 1` | Wajib | Wajib | Wajib |
| 9 | Pemasangan Trailer Lanjutan | `g_trailer_advanced_coupling` | `== 1` | **Wajib** | Opsional | Opsional |
| | **Total Cvars Wajib** | | | **9 / 9** | **8 / 8** | **8 / 8** |

> **Anti-Tamper Mid-Trip (One-Way Latch):** Jika driver mengubah salah satu pengaturan di atas lewat menu Options (`config_local.cfg`) atau Developer Console (`game.log.txt`) di tengah rute, pemindaian tiap **2 detik** langsung mengunci `hardcoreDisqualified = true` di Local Vault & server. **Walaupun pengaturan dikembalikan ke valid sebelum menyelesaikan job, status Hardcore tetap gugur.**

---

## 4. Deteksi Mod Terlarang (Forbidden Mods)

Plugin memindai baris mounting paket mod (`Mounting package`, `[zipfs]`, `[hashfs]`) di `game.log.txt` (dan di-reset otomatis bila profil baru dimuat ulang). Jika nama file/mod mengandung salah satu kata kunci berikut (case-insensitive), job **langsung didiskualifikasi** dari Hardcore Mode:

- **Anti-Damage:** `no damage`, `no_damage`, `nodamage`, `zero damage`, `0% damage`
- **BBM Gratis / Tak Terbatas:** `unlimited fuel`, `infinite fuel`, `infinit fuel`, `free fuel`
- **Anti-Polisi / Tilang:** `no police`, `no fines`, `nofines`
- **Anti-Kelelahan:** `disable fatigue`, `no fatigue`
- **Penghapus Batas Kecepatan:** `speed limit remover`, `no speed limit`
- **Cheat Ekonomi:** `unlimited money`, `easy money`, `economy mod`

---

## 5. Aturan Kecepatan (Real Miles, Race Miles, Invalid Stats)

Sistem menerapkan **Grace Window (Toleransi Kontinu)** yang dipantau **ganda** di sisi **Client** maupun **Server secara independen** (setiap ping live ~4 detik) dengan latch satu arah:

| Kategori & Game | Real Miles (Wajib Hardcore) | Race Miles (Gugur Hardcore + 2 Poin Penalti) | Invalid Stats (Gugur Hardcore + 5 Poin Penalti + Tidak Masuk Miles Leaderboard) |
| :--- | :--- | :--- | :--- |
| **Truck (ETS2)** | `<= 100 km/h` | `> 100 km/h` terus-menerus `> 20 detik` | `> 180 km/h` terus-menerus `> 10 detik` |
| **Truck (ATS)** | `<= 130 km/h` (~80 mph) | `> 130 km/h` terus-menerus `> 20 detik` | `> 180 km/h` (~112 mph) terus-menerus `> 10 detik` |
| **Bus / Coaches (ETS2)** | `<= 110 km/h` (`Coaches Real Miles`) | `> 110 km/h` terus-menerus `> 20 detik` (`Coaches Race Miles`) | `> 180 km/h` terus-menerus `> 10 detik` |
| **Car / Road Trip (ATS)** | `<= 140 km/h` (87 mph, `Road Trip Real Miles`) | `> 140 km/h` terus-menerus `> 20 detik` (`Road Trip Race Miles`) | `> 180 km/h` (112 mph) terus-menerus `> 10 detik` |

- Jika kecepatan sempat melewati batas Real Miles tapi turun kembali **sebelum 20 detik**, timer cooldown di-reset ke `0` dan status **Real Miles tetap aman**.
- Jika kecepatan sempat melewati `180 km/h` tapi turun kembali **sebelum 10 detik**, tidak masuk `Invalid Stats` (tetapi jika streak `> realMilesLimit` mencapai 20 detik tetap jatuh ke `Race Miles`).
- **Speeding terhadap rambu jalan (`hardcore_speeding_seconds`)**: dihitung setiap detik saat rambu jalan `> 40 km/h` dan kecepatan `> (rambu + 5 km/h)`. Ini **tidak** menggugurkan Hardcore secara langsung, tetapi **memotong Hardcore Points (HP)** (lihat Bagian 8).

---

## 6. Seluruh Syarat Diskualifikasi (Hard Disqualifiers)

Sebuah job dinyatakan `isHardcore = true` jika **SEMUA** syarat di bawah terpenuhi (0 alasan diskualifikasi):

| Syarat | Truck (ETS2 & ATS) | Bus / Coaches (ETS2) | Car / Road Trip (ATS) |
| :--- | :---: | :---: | :---: |
| Lolos Cvars & Bebas Mod Terlarang saat Job Start | Wajib (9 cvars) | Wajib (8 cvars) | Wajib (8 cvars) |
| Tidak mengubah pengaturan / melanggar di tengah rute | Wajib | Wajib | Wajib |
| Lolos Cvars & Bebas Mod Terlarang saat Job Finish | Wajib (9 cvars) | Wajib (8 cvars) | Wajib (8 cvars) |
| Jarak Tempuh Efektif (`km`) | `>= 250 km` | `>= 250 km` | `>= 250 km` |
| Konsumsi BBM (`fuelUsedL`) | `> 0 L` | `> 0 L` | `> 0 L` |
| Klasifikasi Kecepatan | `Real Miles` | `Coaches Real Miles` | `Road Trip Real Miles` |
| Tanpa Teleportasi / Kamera 0 / Speedhack | Wajib | Wajib | Wajib |
| Tanpa Rute Berulang dalam 24 Jam (asal, tujuan, kategori sama) | Wajib | Wajib | Wajib |
| Tanpa Auto Park / Auto Load (`autoParkUsed`) | **Wajib** | Dikecualikan | Dikecualikan |
| Massa Kargo (`cargoMass > 0`) | **Wajib** | Dikecualikan (`0`) | Dikecualikan (`0`) |
| Kepuasan Penumpang (`passengerSatisfaction`) | Tidak berlaku | **Wajib `>= 60%`** | Tidak berlaku |

### Detail Mekanisme Anti-Cheat di Client & Server

1. **Anti-Teleport (Kamera 0 / F9 / `goto`):** Diukur dari perpindahan koordinat 2D `(x, z)` setiap `>= 1 detik` saat tidak pause. Jika loncatan jarak `> 300 m` **dan** kecepatan semu `> 360 km/h` di luar transit resmi (`ferry` / `train`), langsung terdeteksi sebagai teleportasi (gugur Hardcore).
2. **Anti-Speedhack / Time Warp:** Membandingkan rasio waktu in-game terhadap waktu nyata (`dt_game_sec / dt_wall`). Lompatan waktu `>= 10 menit` (tidur, feri, kereta) diabaikan secara sah. Jika `time_ratio > 26.0` selama **3 tick berturut-turut**, langsung gugur Hardcore.
3. **Anti-Farming Distance Cap:** Jarak efektif dibatasi maksimal **`1.25x` (+25%) dari `plannedDistanceKm`**.
4. **Monotonic High-Water Mark:** Damage (`vehicle`, `trailer`, `cargo`), `maxSpeedKmh`, `speedCompliance`, `fines`, `minPassengerSatisfaction`, `comfortScore` (minimum), dan `hardcoreDisqualified` dikunci satu arah di checkpoint sehingga tidak bisa diturunkan lewat restart atau edit payload.

---

## 7. Sistem Penilaian 5 Bintang (`deliveryRating`)

Setiap job dinilai dalam **5 aspek** (masing-masing skala **0-5 bintang**, dengan Efisiensi BBM bernilai kontinu `0.00-5.00`), lalu dirata-rata dalam **desimal murni hingga 2 angka di belakang koma** menjadi **Bintang Akhir (`totalStars`, contoh `4.75`, `4.6`, `3.25`)**. Nilai sempurna **`5 / 5 ★`** hanya didapat bila seluruh 5 aspek mencapai 5 penuh tanpa penalti:

```text
totalStars = round(((distanceStars + aspek2Stars + damageStars + fuelStars + finesStars) / 5) * 100) / 100
```

### Aspek 1: Jarak Tempuh (`distanceStars`) - Semua Kategori

| Jarak Tempuh Efektif | Bintang |
| :--- | :---: |
| `>= 1.250 km` | 5 ★ |
| `>= 1.000 km` | 4 ★ |
| `>= 750 km` | 3 ★ |
| `>= 500 km` | 2 ★ |
| `>= 250 km` | 1 ★ |
| `< 250 km` | 0 ★ *(Otomatis gugur Hardcore)* |

### Aspek 2: Parameter Khusus Kategori (`massStars`)

| Bintang | Truck: Berat Kargo (`massTons`) | Bus / Coaches: Layanan & Kenyamanan (`0.70 x Kepuasan + 0.30 x Comfort`) | Car / Road Trip: Kenyamanan Berkendara (`comfortScore`) |
| :-: | :--- | :--- | :--- |
| **5 ★** | `>= 30 ton` | `>= 95` | `>= 95` |
| **4 ★** | `>= 25 ton` | `>= 88` | `>= 85` |
| **3 ★** | `>= 20 ton` | `>= 78` | `>= 75` |
| **2 ★** | `>= 15 ton` | `>= 65` | `>= 60` |
| **1 ★** | `>= 10 ton` | `>= 50` | `>= 45` |
| **0 ★** | `< 10 ton` | `< 50` | `< 45` |

### Aspek 3: Kondisi & Kerusakan (`damageStars`)

Nilai yang dinilai (`maxDmg`, diambil dari kerusakan in-game selama perjalanan):
- **Truck:** `max(vehicleDmg, trailerDmg, cargoDmg)`
- **Bus / Coaches:** `vehicleDmg`
- **Car / Road Trip:** `max(vehicleDmg, cargoDmg)`

| Kerusakan Tertinggi (`maxDmg`) | Bintang |
| :--- | :---: |
| `0%` | 5 ★ |
| `<= 10%` | 4 ★ |
| `<= 20%` | 3 ★ |
| `<= 30%` | 2 ★ |
| `<= 40%` | 1 ★ |
| `> 40%` | 0 ★ |

### Aspek 4: Efisiensi Bahan Bakar (`fuelStars`, Kontinu `0.00 - 5.00`)

```text
fuelStars = round(clamp(5 - (L_per_100km - ideal) / ideal, 0, 5) * 100) / 100
```

| Kategori & Game | Konsumsi Ideal (`ideal`) |
| :--- | :---: |
| **ETS2 Truck** | `38.0 L / 100 km` |
| **ATS Truck** | `42.0 L / 100 km` |
| **ETS2 Bus / Coaches** | `32.0 L / 100 km` |
| **ATS Car / Road Trip** | `12.0 L / 100 km` |

### Aspek 5: Kepatuhan Lalu Lintas (`finesStars`) - Semua Kategori

| Jumlah Tilang (`finesCount`) | Bintang |
| :--- | :---: |
| `0` tilang | 5 ★ |
| `1` tilang | 4 ★ |
| `2` tilang | 3 ★ |
| `3` tilang | 2 ★ |
| `4` tilang | 1 ★ |
| `>= 5` tilang | 0 ★ |

### Kalibrasi G-Force Comfort (`comfortScore`, 0-100)

Skor `comfortScore` dimulai dari **`100`** di awal perjalanan dan **terakumulasi sepanjang 1 perjalanan penuh** (bukan dari 1x manuver saja). Terdapat **cooldown 3 detik** per jenis manuver agar 1 kejadian tidak terhitung berkali-kali, dan nilai minimum dikunci di server.

> **Penting:** Untuk **Truck**, G-Force **hanya dicatat sebagai statistik berkendara** dan **TIDAK memengaruhi bintang maupun Hardcore Points (HP)** (Truck tetap dinilai dari Berat Kargo). G-Force hanya dipakai pada penilaian Hardcore **Bus / Coaches** dan **Car / Road Trip**.

```text
comfortScore = clamp(100 - (4 x remKeras) - (3 x belokTajam) - (2 x akselKasar), 0, 100)
```

| Kendaraan | Rem Keras (-4 poin) | Belok Tajam (-3 poin) | Akselerasi Kasar (-2 poin) | Pengaruh ke Hardcore |
| :--- | :---: | :---: | :---: | :--- |
| **Bus / Coaches (ETS2)** | `> 0.45 G` | `> 0.35 G` | `< -0.35 G` | 30% Aspek #2, bonus HP, & `-1 ★` jika `< 50` |
| **Car / Road Trip (ATS)** | `> 0.55 G` | `> 0.45 G` | `< -0.45 G` | 100% Aspek #2 & bonus HP (`0.15 x comfort`) |
| **Truck (ETS2 & ATS)** | `> 0.45 G` | `> 0.35 G` | `< -0.35 G` | **Hanya statistik** (tidak potong bintang/HP) |

### Sistem Penalti Kelelahan Bertingkat (`restOverdueMinutes`, Waktu In-Game)

Kelelahan dibaca dari timer istirahat di dalam game (`next_rest_stop`) saat nilainya melewati 0 (satuan **menit waktu in-game**; di jalan tol skala `1:19`, 30 menit in-game setara ~1,5 menit waktu nyata):

| Keterlambatan Istirahat (Waktu In-Game) | Perkiraan di Tol (`1:19`) | Potongan Bintang | Potongan `baseBonus` HP |
| :--- | :--- | :---: | :---: |
| `<= 30 menit` *(toleransi cari rest area)* | `<= 1,5 menit` | `0` | `0%` |
| `31 - 60 menit` *(ringan)* | `~1,5 - 3 menit` | `0` *(bintang aman)* | `-15%` |
| `61 - 120 menit` *(sedang)* | `~3 - 6 menit` | `-1 ★` | `-30%` |
| `> 120 menit` *(berat)* | `> 6 menit` | `-2 ★` | `-50%` |

### Pengurangan & Reset Bintang Akhir (`totalStars`)

- **Terlambat (`isLate`):** `-2 bintang` (minimal `0`).
  - *Truck & Road Trip:* `game_time_minutes > contract_deadline_min`.
  - *Coaches:* keterlambatan pada halte terakhir (`delay_minutes > 0`).
- **Mengemudi Terlalu Lelah (`restOverdueMinutes`):** bertingkat sesuai tabel di atas (`31-60 mnt`: 0 bintang, `61-120 mnt`: `-1 ★`, `> 120 mnt`: `-2 ★`).
- **Gaya Berkendara Terlalu Kasar pada Coaches (`comfortScore < 50` akumulasi 1 perjalanan):** `-1 bintang` (minimal `0`).
- **Bintang Akhir Mencapai `0 ★`:** otomatis **gugur Hardcore** (`isHardcore = false`, `HP = 0`, tanpa bonus NC/XP Hardcore).
- **Gugur Syarat Hardcore (`!isEligible` atau bukan Real Miles):** **`totalStars = 0`**.

---

## 8. Perhitungan Hardcore Points (HP)

Jika `isHardcore = true`, server menghitung **Hardcore Points (HP)** dengan urutan berikut:

```text
Step 1: Hitung baseBonus
  baseBonus = (0.4 x km) + secondaryBonus

  Nilai secondaryBonus per kategori:
  - Truck          : 0.35 x massTons
  - Bus / Coaches  : (0.35 x passengerSatisfaction) + (0.25 x punctualityRate) + (0.15 x comfortScore)
  - Car / Road Trip: 0.15 x comfortScore

Step 2: Pengali Penalti Simulasi (kumulatif pada baseBonus)
  - Terlambat (isLate)                : baseBonus x 0.50  (-50%)
  - Kelelahan 31-60 mnt in-game       : baseBonus x 0.85  (-15%, 0 bintang)
  - Kelelahan 61-120 mnt in-game      : baseBonus x 0.70  (-30%, -1 bintang)
  - Kelelahan > 120 mnt in-game       : baseBonus x 0.50  (-50%, -2 bintang)
  - Speeding rambu (> 10% durasi)     : -5% per menit kelebihan (dibulatkan ke atas, maks -100%)

Step 3: Kurangi Biaya Metrik
  HP = max(0, round(baseBonus - (0.4 x L_per_100km) - (1.0 x maxDmgPct) - (5.0 x finesCount)))
```

Jika `isHardcore = false`, maka **`HP = 0`**.

---

## 9. Bonus Ekonomi (NC & XP) dari Hardcore Mode

Ketika sebuah job lolos `isHardcore = true`, driver mendapatkan **bonus NC berjenjang** berdasarkan **`totalStars` (`hardcoreRating`)** dari `rewardJob` (`rewardKm + cargoRevenue`) serta **bonus XP**:

| Bintang Akhir (`hardcoreRating`) | Bonus NC Hardcore (`reward.hardcore`) | Bonus XP Hardcore (`xp.hardcore`) |
| :---: | :---: | :---: |
| **4.00 - 5.00 ★** | **`+100%`** (`1.0 x rewardJob`) | **`+0.5 XP / km`** (2x XP dasar) |
| **3.00 - 3.99 ★** | **`+60%`** (`0.6 x rewardJob`) | **`+0.5 XP / km`** |
| **2.00 - 2.99 ★** | **`+40%`** (`0.4 x rewardJob`) | **`+0.5 XP / km`** |
| **0.01 - 1.99 ★** | **`+20%`** (`0.2 x rewardJob`) | **`+0.5 XP / km`** |
| **0 ★ / Gugur (`isHardcore = false`)** | **`0 NC`** | **`0 XP`** |

Ringkasan `rewardJob`:

```text
rewardJob = round(km x 0.2) + round(km x lockedCargoPrice)
```

- Default `lockedCargoPrice`: `1.5 NC/km` (Truck & Road Trip) atau `2.0 NC/km` (Coaches), mengikuti fluktuasi harga pasar kargo / tarif terminal.
- Bonus `reward.hardcore` ikut masuk ke `subTotal` (bersama `reward.base` / `special`, `event`, `userBoost`, `truckersmp` / `haulmp`) sebelum pajak progresif (`5%`-`20%`), sedangkan `booster` dan `nismaraplus` ditambahkan setelah pajak.

---

## 10. Pengaruh di Website & Leaderboard

- **Detail Job (`/jobs/[jobId]`):** menampilkan kartu **Mode & Penilaian Hardcore**:
  - Jika **Lolos Hardcore:** menampilkan total rating (`X/5`), Hardcore Points, Bonus NC, rincian **5 parameter beserta nilai aktual & rating bintangnya**, serta catatan penalti bila ada.
  - Jika **Tidak Lolos Hardcore:** menampilkan daftar penyebab ketidaklolosan dalam bahasa driver yang jelas serta checklist pengaturan game yang terbaca saat perjalanan.
- **Filter Divisi (`/jobs` & `/leaderboard`):** terpisah menjadi **All**, **Truck**, **Coaches**, dan **Road Trip**.
- **Miles Leaderboard (`category = distance`):** mengecualikan semua job dengan `Invalid Stats` (`> 180 km/h` > 10 detik) di semua divisi (Truck, Coaches, maupun Road Trip).
