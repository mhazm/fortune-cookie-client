# AGENTS.md — NismaraTracker & Nismara Companion

Panduan arsitektur, alur build, dan aturan **DO & DON'T** untuk repositori **`nismara-tracker`** (`fortune-cookie-client`, Private).
> Histori detail fase implementasi terdahulu (Phases 1–18) diarsipkan di `docs/ARCHITECTURE_HISTORY.md`. Aturan khusus tambahan berada di `.agents/rules/`.

---

## 1. Gambaran Umum & Tech Stack

Repositori ini mencakup tiga komponen client untuk **~300+ driver aktif Nismara Transport** di **Euro Truck Simulator 2 (ETS2)** dan **American Truck Simulator (ATS)**:

1. **In-Game Telemetry & Overlay Plugin (`NismaraTracker.dll`)**
   - **C++20 (MSVC x64)**, static runtime `/MT` (Release) / `/MTd` (Debug), `/DELAYLOAD` untuk DLL Ultralight.
   - **SCS Telemetry SDK v1.01** (`scs-sdk/include/`, termasuk dukungan **ETS2 Coaches DLC**).
   - **DirectX 11 (`Present` #8, `ResizeBuffers` #13)** via **MinHook x64**, input/mouse lock bypass via **WndProc** (`F11`) & **DirectInput8** (`GetDeviceState` #9, `GetDeviceData` #10).
   - **Renderer Utama**: **Ultralight 2.0 WebKit** (`src/ui/web_surface_bridge.cpp` + `phone-ui/`), fallback otomatis ke **Dear ImGui** + WIC (`windowscodecs.lib`).
   - **Networking & Security**: Async **WinHTTP** worker thread (`ApiClient`), `nlohmann/json`, HMAC-SHA256 signing & DPAPI (`client_security.cpp`), Discord RPC (`discord_rpc.cpp`), deteksi server (`Singleplayer`, `SCS Convoy`, `TruckersMP`, `HaulMP`).
2. **In-Game Companion Phone UI (`phone-ui/`)**
   - React 19 + TypeScript + Tailwind CSS v4 (Vite base `./`), dirender di viewport Companion Phone (`350×758`) oleh Ultralight.
3. **Desktop Hub (`nismara-companion/`)**
   - **Tauri v2 (Rust 2024 + React 19 + Tailwind CSS v4)**.
   - Gatekeeper Win32 Named Mutex (`Global\NismaraCompanionRunning`) + Cross-Platform Heartbeat file.
   - **Ultra-Low-Power Tray Mode**: saat masuk System Tray (`X`, klik tray, `launch_client`), jendela WebView2 dihancurkan (0 MB WebView2 RAM) dan **Windows 11 Efficiency Mode** (EcoQoS + `IDLE_PRIORITY_CLASS` + working-set trim) aktif otomatis; Rust process, tray icon, dan Gatekeeper tetap hidup.
   - **Distribusi & Auto-Updater**: Private GitHub Actions (Windows NSIS + Linux AppImage/deb dengan `NismaraTracker.dll` asli untuk Proton/Wine) → **Cloudflare R2 (`https://releases.nismara.web.id/latest.json`)**.

**Backend terpisah**: seluruh API mengarah ke `nismara-tracker-server` (`companion.nismara.web.id` / `http://localhost:3100`), **bukan** ke website Vercel (`transport.nismara.web.id`).

---

## 2. Peta Direktori Penting

```text
nismara-tracker/
├── CMakeLists.txt                       # Build C++20 x64, /MT, /DELAYLOAD Ultralight
├── .github/workflows/release.yml        # CI/CD Windows + Linux -> Cloudflare R2
├── scripts/generate-updater-manifest.mjs# Generator latest.json & version.json Tauri v2
├── include/core/ & src/core/            # telemetry_state, scs_callbacks, config_manager,
│                                        # profile_validator, api_client, server_detector,
│                                        # client_security, discord_rpc, logger
├── include/hooks/ & src/hooks/          # dx11_hook, wndproc_hook
├── include/ui/ & src/ui/                # web_surface_bridge, tablet_gui, texture_manager
├── phone-ui/                            # React 19 UI in-game (build -> src-tauri/resources/web-ui)
├── nismara-companion/
│   ├── src/                             # App.tsx (3-card launcher, Settings, Events, News) & ChangelogView.tsx
│   └── src-tauri/
│       ├── tauri.conf.json              # Updater endpoint: https://releases.nismara.web.id/latest.json
│       ├── src/lib.rs & security.rs     # Tray Efficiency Mode, OAuth2, DPAPI, Steam/MP detector, Home Dir
│       └── resources/                   # NismaraTracker.dll, runtime/ (Ultralight), web-ui/
└── bin/NismaraTracker.dll               # Output standalone Release x64
```

**Folder Instalasi User (`%LOCALAPPDATA%\Nismara Companion\`)**: `nismara-companion.exe` di root; seluruh dependensi (`NismaraTracker.dll`, `runtime/`, `web-ui/`) wajib berada di subfolder `resources/`.
**Data & Config User**: Disimpan di `Documents\<Game>\` (`nismara_config.dat`, `wallpapers/`, heartbeat) atau custom `ets2_home_dir`/`ats_home_dir`, bukan di `bin/win_x64/plugins/`.

---

## 3. Aturan Skema MongoDB Ringkas (Untuk Sinkronisasi Client)

- `currencies` & `points`: query memakai `userId: String(user.discordId)` + `guildId: "863959415702028318"`. `points.totalPoints` = **poin penalti** (skala 0–50, ideal 0).
- `fleets` & `garages`: query memakai `owner: ObjectId(user._id)`.
  - `fleets.wear.unfix_*` **SUDAH dalam skala 0–100%** (contoh `2.84` = `2.84%`) — **JANGAN dikali 100**.
  - `fleets.maintenance.{engine,tires,transmission,brakes}` adalah **Target Odometer Servis Berikutnya (km)**, bukan jarak sejak servis terakhir.
  - `garages.safeboxStock` = jumlah **tiket hapus penalti** (1 tiket = 1 poin), bukan saldo NC.

---

## 4. Workflow Build & Pengujian Standar

```powershell
# 1. Phone UI (React 19 -> Companion resources)
cd "d:\Project\Nismara Transport\Project\nismara-tracker\phone-ui"
npm run build
Copy-Item -Recurse -Force "dist\*" "..\nismara-companion\src-tauri\resources\web-ui\"

# 2. C++20 Plugin (Release x64)
cd "d:\Project\Nismara Transport\Project\nismara-tracker"
cmake --build build --config Release
Copy-Item "bin\NismaraTracker.dll" "nismara-companion\src-tauri\resources\NismaraTracker.dll" -Force

# 3. Nismara Companion (Tauri v2)
cd "d:\Project\Nismara Transport\Project\nismara-tracker\nismara-companion"
npm run build
cd src-tauri && cargo test
# Build lokal fase -beta WAJIB --bundles nsis (WiX MSI menolak suffix non-numerik seperti -beta):
npx tauri build --bundles nsis
```

---

## 5. Aturan Kritis: DO & DON'T

### DO
- **Penamaan UI**: Selalu gunakan **"Companion Phone"** dan **"Nismara OS"** (bukan "iPhone 16" atau "iOS 18").
- **Identitas Truk & Filter Game**: Ambil identitas truk & gigi 100% dari SCS SDK (`SCS_TELEMETRY_EVENT_configuration` `"truck"`), lalu panggil `MatchActiveFleet()` dengan filter game (`ETS2` vs `ATS`).
- **Scroll `phone-ui/`**: Gunakan `<div data-scroll-container="true" className="scroll-area">` dengan inner column wrapper agar konten tidak terpotong Flexbox.
- **Exception Safety C++**: Bungkus semua callback SCS SDK dan `std::thread` dengan top-level `try { ... } catch (...) {}`. Pisahkan Win32 SEH (`__try/__except`) ke helper statis murni (hindari MSVC C2712/C2713).
- **Safe JSON & Runtime Check**: Gunakan helper `SafeJson*` (`SafeJsonString`, dll.) agar field `null` dari MongoDB tidak melempar `nlohmann::json::type_error.302`. Verifikasi fisik DLL Ultralight (`exists` + `LoadLibraryW`) sebelum inisialisasi agar fallback ke ImGui tanpa crash SEH `0xC06D007E`.
- **ImGui Font**: Gunakan default constructor `ImFontConfig cfg;` (bukan `= {}` yang membuat `ExtraSizeScale = 0.0f` → division by zero) dan sediakan fallback font untuk Proton/Wine.
- **Gatekeeper & Job Tracking**: Pertahankan `IsCompanionAppRunning()` (`Global\NismaraCompanionRunning` + cross-platform heartbeat) baik untuk overlay `F11` maupun pencatatan job (`/jobs/start`, `/complete`, `/cancel`).
- **Anti-Cheat & Checkpoint**: Deteksi teleportasi/Cam 0 via koordinat 2D Euclidean ($\Delta d > 300\text{ m}$ & $v > 360\text{ km/h}$), gunakan `player.use.ferry`/`train` untuk transit legal dan lompatan waktu diskret $\ge 10\text{ menit}$ untuk tidur (tanpa stopwatch waktu nyata). Hitung progres job dari `drivenDistanceKm` (mulai 0 km), pertahankan cap `+25%` `plannedDistanceKm`, dual-trigger checkpoint + `SetUnhandledExceptionFilter` crash flush, dan sampling breadcrumb $\ge 300\text{ m}$ / $\ge 15^\circ$ (maks 15.000 titik).
- **Zero Hardcoded Paths/Tokens**: Gunakan deteksi dinamis lintas OS (`libraryfolders.vdf`, custom home dir) dan default kosong untuk user baru.
- **Guardrail Tambahan**: Ikuti `.agents/rules/tauri-prerelease-versioning.md`, `.agents/rules/changelog-writing-standard.md`, dan `.agents/rules/notion-skills-persistence.md`.

### DON'T
- **JANGAN** hook `IDirectInput8W::CreateDevice` (VTable #3) — akan menyebabkan game langsung crash saat mencolokkan Steering Wheel/Joystick/Gamepad. Hanya hook `GetDeviceState` (#9) & `GetDeviceData` (#10) pada `GUID_SysMouse`.
- **JANGAN** lupa `Release()` `ID3D11RenderTargetView` sebelum memanggil `ResizeBuffers` asli di `dx11_hook.cpp` (crash saat Alt-Tab/resize).
- **JANGAN** lakukan request WinHTTP sinkron di thread DX11 `Present` atau callback SCS SDK (kecuali crash filter darurat).
- **JANGAN** ubah `/MT` menjadi `/MD` pada build Windows, atau duplikasi folder `runtime/`/`web-ui/` ke root instalasi Companion.
- **JANGAN** overwrite `fleet.odometer` dari odometer truk in-game, atau hardcode nomor lambung saat `has_matched_fleet == false` (tampilkan `SEWA`/`[UNREGISTERED]`).
- **JANGAN** tebak truk aktif dari `game.log.txt`, atau pindai `game.log.txt` dari atas ke bawah untuk deteksi server (prioritaskan modul DLL di memori + reverse scan, serta kecualikan host/port tracker server dari deteksi socket multiplayer).
- **JANGAN** arahkan telemetri/job ke website Vercel (`transport.nismara.web.id`), atau jalankan WiX MSI pada versi `-beta`.
- **JANGAN** pakai karakter Unicode non-ASCII eksotis di string C++ ImGui (tampil sebagai `?`), atau `j.value("key", "default")` langsung pada field JSON yang bisa `null`.
