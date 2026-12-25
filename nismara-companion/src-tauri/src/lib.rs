use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::fs;
use std::path::{Path, PathBuf};

mod customization;
mod hud_settings;
mod job_sync;
mod plugin_updater;
mod radio;
mod route_upload;
mod security;
mod sii_dispatcher;
mod storing;
mod system_prereqs;
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc,
};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use tauri::menu::{Menu, MenuItem};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{Emitter, Manager};

#[cfg(target_os = "windows")]
use std::ffi::OsStr;
#[cfg(target_os = "windows")]
use std::os::windows::ffi::OsStrExt;
#[cfg(target_os = "windows")]
use winreg::enums::*;
#[cfg(target_os = "windows")]
use winreg::RegKey;

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct GameInfo {
    pub id: String,
    pub name: String,
    pub steam_app_id: u32,
    pub is_installed: bool,
    pub game_path: String,
    pub exe_path: String,
    pub plugin_dir: String,
    pub plugin_installed: bool,
    pub plugin_path: String,
    pub user_data_dir: String,
    pub config_path: String,
    pub is_running: bool,
    pub plugin_outdated: bool,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct SystemStatus {
    pub companion_version: String,
    pub plugin_version: String,
    pub os_platform: String,
    pub steam_installed: bool,
    pub steam_path: String,
    pub games: Vec<GameInfo>,
    pub gatekeeper_active: bool,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct PluginConfigPayload {
    pub has_token: bool,
    pub token_preview: String,
    pub ets2_config_path: String,
    pub ats_config_path: String,
}

pub struct CompanionGatekeeperGuard {
    #[cfg(target_os = "windows")]
    handle: windows_sys::Win32::Foundation::HANDLE,
    stop_flag: Arc<AtomicBool>,
}

unsafe impl Send for CompanionGatekeeperGuard {}
unsafe impl Sync for CompanionGatekeeperGuard {}

impl Drop for CompanionGatekeeperGuard {
    fn drop(&mut self) {
        self.stop_flag.store(true, Ordering::SeqCst);
        cleanup_heartbeat_files();
        #[cfg(target_os = "windows")]
        {
            if !self.handle.is_null() {
                unsafe {
                    windows_sys::Win32::Foundation::CloseHandle(self.handle);
                }
            }
        }
    }
}

fn get_home_dir() -> Option<PathBuf> {
    #[cfg(target_os = "windows")]
    {
        if let Ok(up) = std::env::var("USERPROFILE") {
            let p = PathBuf::from(up);
            if p.exists() {
                return Some(p);
            }
        }
    }
    if let Ok(home) = std::env::var("HOME") {
        let p = PathBuf::from(home);
        if p.exists() {
            return Some(p);
        }
    }
    None
}

fn detect_default_game_user_dir(game_id: &str) -> PathBuf {
    let folder_name = if game_id == "ats" {
        "American Truck Simulator"
    } else {
        "Euro Truck Simulator 2"
    };

    if let Some(home) = get_home_dir() {
        #[cfg(target_os = "windows")]
        {
            let docs = home.join("Documents").join(folder_name);
            if docs.exists() {
                return docs;
            }
            let onedrive_docs = home.join("OneDrive").join("Documents").join(folder_name);
            if onedrive_docs.exists() {
                return onedrive_docs;
            }
            return docs;
        }

        #[cfg(target_os = "macos")]
        {
            return home
                .join("Library")
                .join("Application Support")
                .join(folder_name);
        }

        #[cfg(not(any(target_os = "windows", target_os = "macos")))]
        {
            if let Ok(xdg) = std::env::var("XDG_DATA_HOME") {
                let xdg_path = PathBuf::from(xdg);
                if xdg_path.exists() {
                    return xdg_path.join(folder_name);
                }
            }
            return home.join(".local").join("share").join(folder_name);
        }
    }

    PathBuf::from(folder_name)
}

fn get_primary_game_user_dir(game_id: &str) -> PathBuf {
    let cfg_path = get_companion_data_dir().join("config.dat");
    let map = read_kv_config(&cfg_path);
    let key = if game_id == "ats" { "ats_home_dir" } else { "ets2_home_dir" };
    if let Some(custom) = map.get(key) {
        let trimmed = custom.trim();
        if !trimmed.is_empty() {
            let p = PathBuf::from(trimmed);
            if p.exists() && p.is_dir() {
                return p;
            }
        }
    }
    detect_default_game_user_dir(game_id)
}

/// Returns all candidate user data directories for a game (including Steam Proton prefixes on Linux)
fn get_all_game_user_dirs(game_id: &str, libraries: &[PathBuf]) -> Vec<PathBuf> {
    let mut dirs = vec![get_primary_game_user_dir(game_id)];
    let folder_name = if game_id == "ats" {
        "American Truck Simulator"
    } else {
        "Euro Truck Simulator 2"
    };
    let app_id = if game_id == "ats" { "270880" } else { "227300" };

    // On Linux, if the user runs the Windows build of ETS2/ATS under Steam Proton,
    // the game's Documents folder lives inside compatdata/<app_id>/pfx/drive_c/users/steamuser/Documents/<GameName>
    for lib in libraries {
        let proton_docs = lib
            .join("steamapps")
            .join("compatdata")
            .join(app_id)
            .join("pfx")
            .join("drive_c")
            .join("users")
            .join("steamuser")
            .join("Documents")
            .join(folder_name);
        if proton_docs.exists() && !dirs.contains(&proton_docs) {
            dirs.push(proton_docs);
        }
    }

    dirs
}

fn get_companion_root_dir() -> PathBuf {
    #[cfg(target_os = "windows")]
    {
        if let Ok(local_app_data) = std::env::var("LOCALAPPDATA") {
            let trimmed = local_app_data.trim();
            if !trimmed.is_empty() {
                return PathBuf::from(trimmed).join("Nismara Companion");
            }
        }
    }
    if let Some(home) = get_home_dir() {
        return home.join(".local").join("share").join("Nismara Companion");
    }
    std::env::current_exe()
        .ok()
        .and_then(|p| p.parent().map(|d| d.to_path_buf()))
        .unwrap_or_else(|| PathBuf::from("."))
}

fn get_companion_data_dir() -> PathBuf {
    let dir = get_companion_root_dir().join("data");
    let _ = fs::create_dir_all(&dir);
    let _ = fs::create_dir_all(dir.join("wallpapers"));
    dir
}

fn get_companion_logs_dir() -> PathBuf {
    let dir = get_companion_root_dir().join("logs");
    let _ = fs::create_dir_all(&dir);
    dir
}

fn format_local_timestamp() -> String {
    let secs = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    // Civil date/time in UTC+7 (WIB) without extra crate dependency
    let wib = secs + 7 * 3600;
    let days = (wib / 86400) as i64;
    let rem = wib % 86400;
    let hour = rem / 3600;
    let min = (rem % 3600) / 60;
    let sec = rem % 60;
    // Howard Hinnant civil_from_days algorithm
    let z = days + 719468;
    let era = if z >= 0 { z } else { z - 146096 } / 146097;
    let doe = (z - era * 146097) as u64;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = (yoe as i64) + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let year = if m <= 2 { y + 1 } else { y };
    format!("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", year, m, d, hour, min, sec)
}

fn companion_log(level: &str, message: &str) {
    use std::io::Write;
    let logs_dir = get_companion_logs_dir();
    let log_path = logs_dir.join("companion.log");

    // Auto-rotate at 5 MB
    if let Ok(meta) = fs::metadata(&log_path) {
        if meta.len() >= 5 * 1024 * 1024 {
            let prev = logs_dir.join("companion.prev.log");
            let _ = fs::remove_file(&prev);
            let _ = fs::rename(&log_path, &prev);
        }
    }

    if let Ok(mut file) = fs::OpenOptions::new().create(true).append(true).open(&log_path) {
        let _ = writeln!(file, "{} [{}] {}", format_local_timestamp(), level, message);
    }
}

fn install_panic_crash_logger() {
    let default_hook = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |panic_info| {
        let ts = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let crash_path = get_companion_logs_dir().join(format!("crash_companion_{}.log", ts));
        let report = format!(
            "=== NISMARA COMPANION CRASH REPORT ===\n\
             Timestamp : {}\n\
             Version   : v{}\n\
             OS        : {} ({})\n\
             Details   : {}\n\
             ======================================\n",
            format_local_timestamp(),
            env!("CARGO_PKG_VERSION"),
            std::env::consts::OS,
            std::env::consts::ARCH,
            panic_info
        );
        let _ = fs::write(&crash_path, &report);
        companion_log("ERROR", &format!("PANIC CRASH saved to {:?}: {}", crash_path, panic_info));
        default_hook(panic_info);
    }));
}

fn cleanup_stale_up_directory() {
    let mut candidates = vec![get_companion_root_dir().join("_up_")];
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            let up = dir.join("_up_");
            if !candidates.contains(&up) {
                candidates.push(up);
            }
        }
    }
    for up in candidates {
        if up.exists() && up.is_dir() {
            if fs::remove_dir_all(&up).is_ok() {
                companion_log("INFO ", &format!("Cleaned up legacy folder: {:?}", up));
            }
        }
    }
}

fn migrate_legacy_documents_storage() {
    let data_dir = get_companion_data_dir();
    let dst_sess = data_dir.join("session.dat");
    let dst_cfg = data_dir.join("config.dat");
    let dst_walls = data_dir.join("wallpapers");
    let _ = fs::create_dir_all(&dst_walls);

    for game_id in ["ets2", "ats"] {
        let old_dir = get_primary_game_user_dir(game_id);
        if !old_dir.exists() {
            continue;
        }

        let old_sess = old_dir.join("nismara_session.dat");
        if old_sess.exists() {
            if !dst_sess.exists() {
                let _ = fs::copy(&old_sess, &dst_sess);
            }
            let _ = fs::remove_file(&old_sess);
            companion_log("INFO ", &format!("Migrated legacy session from {:?}", old_sess));
        }

        let old_cfg = old_dir.join("nismara_config.dat");
        if old_cfg.exists() {
            if !dst_cfg.exists() {
                let _ = fs::copy(&old_cfg, &dst_cfg);
            }
            let _ = fs::remove_file(&old_cfg);
            companion_log("INFO ", &format!("Migrated legacy config from {:?}", old_cfg));
        }

        let old_hb = old_dir.join("nismara_companion_alive.lock");
        if old_hb.exists() {
            let _ = fs::remove_file(&old_hb);
        }

        let old_dbg = old_dir.join("nismara_debug.log");
        if old_dbg.exists() {
            let _ = fs::remove_file(&old_dbg);
        }

        let old_tdbg = old_dir.join("nismara_tracker_debug.log");
        if old_tdbg.exists() {
            let _ = fs::remove_file(&old_tdbg);
        }

        let old_walls = old_dir.join("wallpapers");
        if old_walls.exists() && old_walls.is_dir() {
            if let Ok(entries) = fs::read_dir(&old_walls) {
                for entry in entries.flatten() {
                    let p = entry.path();
                    if p.is_file() {
                        if let Some(name) = p.file_name() {
                            let target = dst_walls.join(name);
                            if !target.exists() {
                                let _ = fs::copy(&p, &target);
                            }
                        }
                    }
                }
            }
            let _ = fs::remove_dir_all(&old_walls);
        }
    }
}

fn log_startup_diagnostics() {
    companion_log(
        "INFO ",
        &format!(
            "Nismara Companion launch (v{}) | OS: {} ({}) | Host: {}",
            env!("CARGO_PKG_VERSION"),
            std::env::consts::OS,
            std::env::consts::ARCH,
            security::get_device_name()
        ),
    );
    companion_log("INFO ", &format!(" - Install dir: {:?}", get_companion_root_dir()));
    companion_log("INFO ", &format!(" - Data dir   : {:?}", get_companion_data_dir()));
    companion_log("INFO ", &format!(" - Logs dir   : {:?}", get_companion_logs_dir()));

    let prereq = system_prereqs::check_system_prereqs_blocking();
    companion_log(
        if prereq.vc_redist_ok { "INFO " } else { "WARN " },
        &format!(
            " - VC++ Runtime (x64): {} (version={:?})",
            if prereq.vc_redist_ok { "OK" } else { "OUTDATED/MISSING (< 14.40)" },
            prereq.vc_redist_version
        ),
    );

    let steam_opt = get_steam_path();
    let libraries = steam_opt
        .as_ref()
        .map(|sp| get_all_steam_library_folders(sp))
        .unwrap_or_default();
    let games = detect_games(&libraries, None, None, None, None);

    let bundled_dll = find_bundled_plugin_source("NismaraTracker.dll");
    let bundled_hash = bundled_dll
        .as_deref()
        .and_then(security::sha256_file_hex_upper)
        .unwrap_or_else(|| "N/A".to_string());

    for g in &games {
        if g.is_installed {
            companion_log("INFO ", &format!("Game directory OK ({}): {}", g.id, g.exe_path));
            if g.id == "ets2" || g.id == "ats" {
                companion_log("INFO ", &format!(" - Game docs ({}): {}", g.id, g.user_data_dir));
                let p_path = PathBuf::from(&g.plugin_path);
                if p_path.exists() {
                    let ingame_hash = security::sha256_file_hex_upper(&p_path)
                        .unwrap_or_else(|| "ERR".to_string());
                    companion_log("INFO ", &format!(" - Telemetry ({}) installed hash: {}", g.id, ingame_hash));
                    companion_log("INFO ", &format!(" - Telemetry ({}) bundled   hash: {}", g.id, bundled_hash));
                    if ingame_hash == bundled_hash {
                        companion_log("INFO ", &format!(" - Telemetry OK ({})", g.id));
                    } else {
                        companion_log("WARN ", &format!(" - Telemetry hash mismatch ({}) -> update queued", g.id));
                    }
                } else {
                    companion_log("WARN ", &format!(" - Telemetry plugin not installed yet ({})", g.id));
                }
            }
        } else {
            companion_log("INFO ", &format!("Game not detected ({})", g.id));
        }
    }
}

fn write_heartbeat_files() {
    let ts = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let payload = format!("alive={}\npid={}\n", ts, std::process::id());
    let hb = get_companion_data_dir().join("companion_alive.lock");
    let _ = fs::write(&hb, &payload);
}

fn cleanup_heartbeat_files() {
    let hb = get_companion_data_dir().join("companion_alive.lock");
    let _ = fs::remove_file(&hb);
}

fn create_companion_gatekeeper() -> CompanionGatekeeperGuard {
    let stop_flag = Arc::new(AtomicBool::new(false));
    let thread_stop = Arc::clone(&stop_flag);

    // Ensure runtime & web-ui are synced to %LOCALAPPDATA%\Nismara Companion
    sync_bundled_runtime_to_local_appdata();

    // Immediately write initial heartbeat files and refresh every 4 seconds
    write_heartbeat_files();
    std::thread::spawn(move || {
        while !thread_stop.load(Ordering::Relaxed) {
            write_heartbeat_files();
            std::thread::sleep(Duration::from_secs(4));
        }
    });

    #[cfg(target_os = "windows")]
    {
        let global_name: Vec<u16> = OsStr::new("Global\\NismaraCompanionRunning")
            .encode_wide()
            .chain(std::iter::once(0))
            .collect();

        let mut handle = unsafe {
            windows_sys::Win32::System::Threading::CreateMutexW(
                std::ptr::null_mut(),
                0,
                global_name.as_ptr(),
            )
        };

        if handle.is_null() {
            let local_name: Vec<u16> = OsStr::new("Local\\NismaraCompanionRunning")
                .encode_wide()
                .chain(std::iter::once(0))
                .collect();

            handle = unsafe {
                windows_sys::Win32::System::Threading::CreateMutexW(
                    std::ptr::null_mut(),
                    0,
                    local_name.as_ptr(),
                )
            };
        }

        CompanionGatekeeperGuard { handle, stop_flag }
    }

    #[cfg(not(target_os = "windows"))]
    {
        CompanionGatekeeperGuard { stop_flag }
    }
}

fn get_steam_path() -> Option<PathBuf> {
    #[cfg(target_os = "windows")]
    {
        let hkcu = RegKey::predef(HKEY_CURRENT_USER);
        if let Ok(steam_key) = hkcu.open_subkey("Software\\Valve\\Steam") {
            if let Ok(path_str) = steam_key.get_value::<String, _>("SteamPath") {
                let p = PathBuf::from(path_str);
                if p.exists() {
                    return Some(p);
                }
            }
        }

        let hklm = RegKey::predef(HKEY_LOCAL_MACHINE);
        if let Ok(steam_key) = hklm.open_subkey("SOFTWARE\\WOW6432Node\\Valve\\Steam") {
            if let Ok(path_str) = steam_key.get_value::<String, _>("InstallPath") {
                let p = PathBuf::from(path_str);
                if p.exists() {
                    return Some(p);
                }
            }
        }
    }

    #[cfg(target_os = "macos")]
    {
        if let Some(home) = get_home_dir() {
            let p = home.join("Library").join("Application Support").join("Steam");
            if p.exists() {
                return Some(p);
            }
        }
    }

    #[cfg(not(any(target_os = "windows", target_os = "macos")))]
    {
        if let Some(home) = get_home_dir() {
            let candidates = [
                home.join(".steam").join("steam"),
                home.join(".local").join("share").join("Steam"),
                home.join(".var")
                    .join("app")
                    .join("com.valvesoftware.Steam")
                    .join(".local")
                    .join("share")
                    .join("Steam"),
            ];
            for cand in candidates {
                if cand.exists() {
                    return Some(cand);
                }
            }
        }
    }

    None
}

fn get_all_steam_library_folders(steam_path: &Path) -> Vec<PathBuf> {
    let mut libraries = vec![steam_path.to_path_buf()];
    let vdf_path = steam_path.join("steamapps").join("libraryfolders.vdf");

    if let Ok(content) = fs::read_to_string(&vdf_path) {
        for line in content.lines() {
            let trimmed = line.trim();
            if trimmed.starts_with("\"path\"") {
                let parts: Vec<&str> = trimmed.split('"').collect();
                if parts.len() >= 4 {
                    let clean = parts[3].replace("\\\\", "\\");
                    let lib_dir = PathBuf::from(clean);
                    if lib_dir.exists() && !libraries.contains(&lib_dir) {
                        libraries.push(lib_dir);
                    }
                }
            }
        }
    }

    libraries
}

fn is_process_running(exe_stem: &str) -> bool {
    #[cfg(target_os = "windows")]
    {
        use windows_sys::Win32::Foundation::CloseHandle;
        use windows_sys::Win32::System::Diagnostics::ToolHelp::{
            CreateToolhelp32Snapshot, Process32FirstW, Process32NextW, PROCESSENTRY32W,
            TH32CS_SNAPPROCESS,
        };

        unsafe {
            let snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if snapshot.is_null() || snapshot == -1isize as _ {
                return false;
            }

            let mut entry: PROCESSENTRY32W = std::mem::zeroed();
            entry.dwSize = std::mem::size_of::<PROCESSENTRY32W>() as u32;

            let target_win = format!("{}.exe", exe_stem).to_lowercase();
            let target_raw = exe_stem.to_lowercase();
            let mut found = false;

            if Process32FirstW(snapshot, &mut entry) != 0 {
                loop {
                    let name_len = entry
                        .szExeFile
                        .iter()
                        .position(|&c| c == 0)
                        .unwrap_or(entry.szExeFile.len());
                    let process_name =
                        String::from_utf16_lossy(&entry.szExeFile[..name_len]).to_lowercase();

                    if process_name == target_win || process_name == target_raw {
                        found = true;
                        break;
                    }

                    if Process32NextW(snapshot, &mut entry) == 0 {
                        break;
                    }
                }
            }

            CloseHandle(snapshot);
            found
        }
    }

    #[cfg(not(target_os = "windows"))]
    {
        if let Ok(output) = std::process::Command::new("pgrep")
            .args(["-i", exe_stem])
            .output()
        {
            return output.status.success();
        }
        false
    }
}

/// Migrates any legacy `nismara_config.dat` and `wallpapers/` out of `plugins/` into `Documents/<Game>/`
fn migrate_legacy_plugin_files(plugin_dir: &Path, user_data_dir: &Path) {
    if !plugin_dir.exists() || plugin_dir == user_data_dir {
        return;
    }

    let _ = fs::create_dir_all(user_data_dir);
    let legacy_cfg = plugin_dir.join("nismara_config.dat");
    let target_cfg = user_data_dir.join("nismara_config.dat");

    if legacy_cfg.exists() {
        if !target_cfg.exists() {
            let _ = fs::copy(&legacy_cfg, &target_cfg);
        }
        let _ = fs::remove_file(&legacy_cfg);
    }

    let legacy_wallpapers = plugin_dir.join("wallpapers");
    let target_wallpapers = user_data_dir.join("wallpapers");
    if legacy_wallpapers.exists() && legacy_wallpapers.is_dir() {
        let _ = fs::create_dir_all(&target_wallpapers);
        if let Ok(entries) = fs::read_dir(&legacy_wallpapers) {
            for entry in entries.flatten() {
                let dest = target_wallpapers.join(entry.file_name());
                if !dest.exists() {
                    let _ = fs::copy(entry.path(), dest);
                }
            }
        }
        let _ = fs::remove_dir_all(&legacy_wallpapers);
    }
}

/// Checks a candidate game installation root for Windows/Proton (.exe), Linux Native, or macOS (.app)
fn probe_game_directory(candidate: &Path, app_name: &str, exe_stem: &str) -> Option<(PathBuf, PathBuf, PathBuf, PathBuf)> {
    // If user selected or pasted a direct executable file path, probe its parent directory
    let owned_parent: PathBuf;
    let candidate = if candidate.is_file() {
        owned_parent = candidate.parent()?.to_path_buf();
        owned_parent.as_path()
    } else {
        candidate
    };

    let win_exe_name = format!("{}.exe", exe_stem);

    // 1. Windows / Steam Proton layout: <root>/bin/win_x64/<exe>.exe
    let win_exe = candidate.join("bin").join("win_x64").join(&win_exe_name);
    if win_exe.exists() {
        let p_dir = candidate.join("bin").join("win_x64").join("plugins");
        let p_file = p_dir.join("NismaraTracker.dll");
        return Some((candidate.to_path_buf(), win_exe, p_dir, p_file));
    }

    // 2. Direct bin/win_x64 folder selected by user
    let direct_win_exe = candidate.join(&win_exe_name);
    if direct_win_exe.exists() {
        let root = candidate
            .parent()
            .and_then(|p| p.parent())
            .map(Path::to_path_buf)
            .unwrap_or_else(|| candidate.to_path_buf());
        let p_dir = candidate.join("plugins");
        let p_file = p_dir.join("NismaraTracker.dll");
        return Some((root, direct_win_exe, p_dir, p_file));
    }

    // 3. Linux Native layout: <root>/bin/linux_x64/<exe>
    let linux_exe = candidate.join("bin").join("linux_x64").join(exe_stem);
    if linux_exe.exists() {
        let p_dir = candidate.join("bin").join("linux_x64").join("plugins");
        let p_file = p_dir.join("libNismaraTracker.so");
        return Some((candidate.to_path_buf(), linux_exe, p_dir, p_file));
    }

    // 4. macOS Native layout: <root>/<AppName>.app/Contents/MacOS/<exe>
    let mac_app_dir = candidate
        .join(format!("{}.app", app_name))
        .join("Contents")
        .join("MacOS");
    let mac_exe = mac_app_dir.join(exe_stem);
    if mac_exe.exists() {
        let p_dir = mac_app_dir.join("plugins");
        let p_file = p_dir.join("libNismaraTracker.dylib");
        return Some((candidate.to_path_buf(), mac_exe, p_dir, p_file));
    }

    None
}

fn is_plugin_binary_outdated(src: &Path, installed: &Path) -> bool {
    if let (Some(s_hash), Some(d_hash)) = (
        security::sha256_file_hex_upper(src),
        security::sha256_file_hex_upper(installed),
    ) {
        return s_hash != d_hash;
    }

    if let (Ok(src_meta), Ok(dst_meta)) = (fs::metadata(src), fs::metadata(installed)) {
        let is_newer = match (src_meta.modified(), dst_meta.modified()) {
            (Ok(s_mod), Ok(d_mod)) => s_mod
                .duration_since(d_mod)
                .map(|d| d.as_secs() > 2)
                .unwrap_or(false),
            _ => false,
        };
        return src_meta.len() != dst_meta.len() || is_newer;
    }

    false
}

fn copy_dir_recursive(src: &Path, dst: &Path) {
    if !src.exists() {
        return;
    }
    let _ = fs::create_dir_all(dst);
    if let Ok(entries) = fs::read_dir(src) {
        for entry in entries.flatten() {
            let src_path = entry.path();
            let dst_path = dst.join(entry.file_name());
            if src_path.is_dir() {
                copy_dir_recursive(&src_path, &dst_path);
            } else {
                let should_copy = match (fs::metadata(&src_path), fs::metadata(&dst_path)) {
                    (Ok(s_meta), Ok(d_meta)) => {
                        let newer = match (s_meta.modified(), d_meta.modified()) {
                            (Ok(s_mod), Ok(d_mod)) => s_mod
                                .duration_since(d_mod)
                                .map(|d| d.as_secs() > 2)
                                .unwrap_or(false),
                            _ => false,
                        };
                        s_meta.len() != d_meta.len() || newer
                    }
                    (Ok(_), Err(_)) => true,
                    _ => false,
                };
                if should_copy {
                    let _ = fs::copy(&src_path, &dst_path);
                }
            }
        }
    }
}

/// Ensures %LOCALAPPDATA%\Nismara Companion\resources\ (runtime, web-ui, NismaraTracker.dll) are always populated
/// directly inside the resources/ directory, without duplicating files outside resources/.
/// Also cleans up any legacy unbundled runtime/ and web-ui/ directories in the install root.
fn sync_bundled_runtime_to_local_appdata() {
    #[cfg(target_os = "windows")]
    {
        if let Ok(local_appdata) = std::env::var("LOCALAPPDATA") {
            let companion_appdata = PathBuf::from(local_appdata).join("Nismara Companion");
            let target_res = companion_appdata.join("resources");
            let _ = fs::create_dir_all(&target_res);

            // Clean up legacy redundant runtime/ & web-ui/ folders in install root if any exist
            let legacy_runtime = companion_appdata.join("runtime");
            if legacy_runtime.exists() {
                let _ = fs::remove_dir_all(&legacy_runtime);
            }
            let legacy_webui = companion_appdata.join("web-ui");
            if legacy_webui.exists() {
                let _ = fs::remove_dir_all(&legacy_webui);
            }

            if let Ok(exe_path) = std::env::current_exe() {
                if let Some(exe_dir) = exe_path.parent() {
                    // 1. Sync runtime (Ultralight WebKit) into resources/runtime
                    let runtime_candidates = [
                        exe_dir.join("resources").join("runtime"),
                        exe_dir.join("resources").join("resources").join("runtime"),
                        exe_dir.join("runtime"),
                        exe_dir.join("..").join("resources").join("runtime"),
                        exe_dir.join("..").join("src-tauri").join("resources").join("runtime"),
                    ];
                    let target_runtime = target_res.join("runtime");
                    for cand in &runtime_candidates {
                        if cand.exists() && cand != &target_runtime {
                            if !target_runtime.exists() {
                                copy_dir_recursive(cand, &target_runtime);
                            }
                            break;
                        }
                    }

                    // 2. Sync web-ui (React 19 Phone UI) into resources/web-ui
                    let webui_candidates = [
                        exe_dir.join("resources").join("web-ui"),
                        exe_dir.join("resources").join("resources").join("web-ui"),
                        exe_dir.join("web-ui"),
                        exe_dir.join("..").join("resources").join("web-ui"),
                        exe_dir.join("..").join("src-tauri").join("resources").join("web-ui"),
                    ];
                    let target_webui = target_res.join("web-ui");
                    for cand in &webui_candidates {
                        if cand.exists() && cand != &target_webui {
                            if !target_webui.exists() {
                                copy_dir_recursive(cand, &target_webui);
                            }
                            break;
                        }
                    }

                    // 3. Sync NismaraTracker.dll to %LOCALAPPDATA%\Nismara Companion\resources\
                    //    ONLY if missing or bundled version is newer (never downgrade a hot-updated plugin).
                    let dll_candidates = [
                        exe_dir.join("resources").join("NismaraTracker.dll"),
                        exe_dir.join("resources").join("resources").join("NismaraTracker.dll"),
                        exe_dir.join("NismaraTracker.dll"),
                        exe_dir.join("..").join("resources").join("NismaraTracker.dll"),
                        exe_dir.join("..").join("src-tauri").join("resources").join("NismaraTracker.dll"),
                        exe_dir.join("..").join("bin").join("NismaraTracker.dll"),
                        exe_dir.join("..").join("..").join("bin").join("NismaraTracker.dll"),
                    ];
                    let target_dll = target_res.join("NismaraTracker.dll");
                    let target_ver_path = target_res.join("plugin_version.txt");
                    let local_ver = fs::read_to_string(&target_ver_path)
                        .ok()
                        .map(|s| s.trim().to_string())
                        .filter(|s| !s.is_empty());
                    let bundled_ver = plugin_updater::get_bundled_plugin_version();
                    let allow_overwrite = plugin_updater::should_overwrite_writable_from_bundled(
                        &bundled_ver,
                        local_ver.as_deref(),
                        target_dll.exists(),
                    );
                    if allow_overwrite {
                        for cand in &dll_candidates {
                            if cand.exists() && cand != &target_dll {
                                let _ = fs::copy(cand, &target_dll);
                                let _ = fs::write(&target_ver_path, format!("{}\n", bundled_ver));
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
}

fn find_bundled_plugin_source(binary_name: &str) -> Option<PathBuf> {
    let writable_cand = plugin_updater::get_writable_resources_dir().join(binary_name);
    if writable_cand.exists() {
        return Some(writable_cand);
    }

    if let Ok(exe_path) = std::env::current_exe() {
        if let Some(parent) = exe_path.parent() {
            let exe_candidates = [
                parent.join("resources").join(binary_name),
                parent.join("_up_").join("resources").join(binary_name),
                parent.join(binary_name),
                parent.join("..").join("resources").join(binary_name),
                parent.join("..").join("bin").join(binary_name),
            ];

            for cand in &exe_candidates {
                if cand.exists() {
                    return Some(cand.clone());
                }
            }
        }
    }

    let candidate_sources = [
        PathBuf::from(format!("resources/{}", binary_name)),
        PathBuf::from(format!("_up_/resources/{}", binary_name)),
        PathBuf::from(format!("../resources/{}", binary_name)),
        PathBuf::from(format!("../../resources/{}", binary_name)),
        PathBuf::from(format!("../bin/{}", binary_name)),
        PathBuf::from(format!("bin/{}", binary_name)),
        PathBuf::from(format!("../../bin/{}", binary_name)),
        PathBuf::from(binary_name),
    ];

    for cand in &candidate_sources {
        if cand.exists() {
            return Some(cand.clone());
        }
    }

    None
}

fn detect_truckersmp(custom_path_opt: Option<&str>) -> GameInfo {
    let mut installed = false;
    let mut exe_path = PathBuf::new();
    let name = "TruckersMP".to_string();

    // 1. Check user-specified custom path if provided
    if let Some(custom) = custom_path_opt {
        let trimmed = custom.trim();
        if !trimmed.is_empty() {
            let p = PathBuf::from(trimmed);
            if p.is_file() && p.exists() {
                installed = true;
                exe_path = p;
            } else if p.is_dir() {
                let candidate = p.join("TruckersMP-Launcher.exe");
                if candidate.exists() {
                    installed = true;
                    exe_path = candidate;
                } else {
                    let legacy_candidate = p.join("Launcher.exe");
                    if legacy_candidate.exists() {
                        installed = true;
                        exe_path = legacy_candidate;
                    }
                }
            }
        }
    }

    // 2. Windows Registry discovery
    #[cfg(target_os = "windows")]
    if !installed {
        let hkcu = RegKey::predef(HKEY_CURRENT_USER);
        if let Ok(key) = hkcu.open_subkey("Software\\TruckersMP") {
            if let Ok(dir) = key.get_value::<String, _>("InstallDir") {
                let cand = PathBuf::from(&dir).join("TruckersMP-Launcher.exe");
                if cand.exists() {
                    installed = true;
                    exe_path = cand;
                }
            }
        }

        if !installed {
            let hklm = RegKey::predef(HKEY_LOCAL_MACHINE);
            if let Ok(key) = hklm.open_subkey("SOFTWARE\\WOW6432Node\\TruckersMP") {
                if let Ok(dir) = key.get_value::<String, _>("InstallDir") {
                    let cand = PathBuf::from(&dir).join("TruckersMP-Launcher.exe");
                    if cand.exists() {
                        installed = true;
                        exe_path = cand;
                    }
                }
            }
        }
    }

    // 3. Common directory discovery
    if !installed {
        if let Some(home) = get_home_dir() {
            let candidates = [
                home.join("AppData").join("Local").join("TruckersMP").join("TruckersMP-Launcher.exe"),
                home.join("AppData").join("Local").join("TruckersMP Launcher").join("TruckersMP-Launcher.exe"),
                home.join("AppData").join("Local").join("Programs").join("TruckersMP").join("TruckersMP-Launcher.exe"),
                home.join("AppData").join("Local").join("Programs").join("TruckersMP Launcher").join("TruckersMP-Launcher.exe"),
                home.join("AppData").join("Roaming").join("TruckersMP").join("TruckersMP-Launcher.exe"),
                PathBuf::from("C:\\Program Files\\TruckersMP\\TruckersMP-Launcher.exe"),
                PathBuf::from("C:\\Program Files\\TruckersMP Launcher\\TruckersMP-Launcher.exe"),
                PathBuf::from("C:\\Program Files (x86)\\TruckersMP Launcher\\TruckersMP-Launcher.exe"),
                PathBuf::from("C:\\ProgramData\\TruckersMP\\TruckersMP-Launcher.exe"),
            ];
            for cand in &candidates {
                if cand.exists() {
                    installed = true;
                    exe_path = cand.clone();
                    break;
                }
            }
        }
    }

    let is_running = is_process_running("TruckersMP-Launcher") || is_process_running("core_ets2mp");

    GameInfo {
        id: "truckersmp".to_string(),
        name,
        steam_app_id: 0,
        is_installed: installed,
        game_path: exe_path.parent().map(|p| p.to_string_lossy().to_string()).unwrap_or_default(),
        exe_path: exe_path.to_string_lossy().to_string(),
        plugin_dir: String::new(),
        plugin_installed: true,
        plugin_path: String::new(),
        user_data_dir: String::new(),
        config_path: String::new(),
        is_running,
        plugin_outdated: false,
    }
}

fn detect_haulmp(custom_path_opt: Option<&str>) -> GameInfo {
    let mut installed = false;
    let mut exe_path = PathBuf::new();
    let name = "HaulMP".to_string();

    // 1. Check user-specified custom path if provided
    if let Some(custom) = custom_path_opt {
        let trimmed = custom.trim();
        if !trimmed.is_empty() {
            let p = PathBuf::from(trimmed);
            if p.is_file() && p.exists() {
                installed = true;
                exe_path = p;
            } else if p.is_dir() {
                let candidate = p.join("HaulMP Launcher.exe");
                if candidate.exists() {
                    installed = true;
                    exe_path = candidate;
                } else {
                    let candidate2 = p.join("HaulMP.exe");
                    if candidate2.exists() {
                        installed = true;
                        exe_path = candidate2;
                    }
                }
            }
        }
    }

    // 2. Common directory discovery
    if !installed {
        if let Some(home) = get_home_dir() {
            let candidates = [
                home.join("AppData").join("Local").join("Programs").join("haulmp-launcher").join("HaulMP Launcher.exe"),
                home.join("AppData").join("Local").join("haulmp-launcher").join("HaulMP Launcher.exe"),
                home.join("AppData").join("Local").join("HaulMP").join("HaulMP.exe"),
                home.join("AppData").join("Roaming").join("HaulMP").join("HaulMP.exe"),
                PathBuf::from("C:\\Program Files\\HaulMP Launcher\\HaulMP Launcher.exe"),
                PathBuf::from("C:\\Program Files\\HaulMP\\HaulMP.exe"),
            ];
            for cand in &candidates {
                if cand.exists() {
                    installed = true;
                    exe_path = cand.clone();
                    break;
                }
            }
        }
    }

    let is_running = is_process_running("HaulMP Launcher") || is_process_running("HaulMP");

    GameInfo {
        id: "haulmp".to_string(),
        name,
        steam_app_id: 0,
        is_installed: installed,
        game_path: exe_path.parent().map(|p| p.to_string_lossy().to_string()).unwrap_or_default(),
        exe_path: exe_path.to_string_lossy().to_string(),
        plugin_dir: String::new(),
        plugin_installed: true,
        plugin_path: String::new(),
        user_data_dir: String::new(),
        config_path: String::new(),
        is_running,
        plugin_outdated: false,
    }
}

fn detect_games(
    libraries: &[PathBuf],
    custom_ets2_path: Option<&str>,
    custom_ats_path: Option<&str>,
    custom_truckersmp_path: Option<&str>,
    custom_haulmp_path: Option<&str>,
) -> Vec<GameInfo> {
    let game_targets = [
        ("ets2", "Euro Truck Simulator 2", 227300u32, "eurotrucks2", custom_ets2_path),
        ("ats", "American Truck Simulator", 270880u32, "amtrucks", custom_ats_path),
    ];

    let mut result = Vec::new();

    for (id, name, app_id, exe_stem, custom_path_opt) in game_targets {
        let mut installed = false;
        let mut game_root = PathBuf::new();
        let mut exe_file = PathBuf::new();
        let mut plugin_dir = PathBuf::new();
        let mut plugin_file = PathBuf::new();
        let mut plugin_found = false;

        let user_data_dir = get_primary_game_user_dir(id);
        let config_path = user_data_dir.join("nismara_config.dat");

        // 1. Check user-specified custom directory if provided
        if let Some(custom) = custom_path_opt {
            let trimmed = custom.trim();
            if !trimmed.is_empty() {
                let candidate_dir = PathBuf::from(trimmed);
                if let Some((root, exe, p_dir, p_file)) =
                    probe_game_directory(&candidate_dir, name, exe_stem)
                {
                    installed = true;
                    game_root = root;
                    exe_file = exe;
                    plugin_dir = p_dir;
                    plugin_file = p_file;
                    plugin_found = plugin_file.exists();
                }
            }
        }

        // 2. Auto-detect across all Steam library folders (libraryfolders.vdf)
        if !installed {
            for lib in libraries {
                let candidate_root = lib.join("steamapps").join("common").join(name);
                if let Some((root, exe, p_dir, p_file)) =
                    probe_game_directory(&candidate_root, name, exe_stem)
                {
                    installed = true;
                    game_root = root;
                    exe_file = exe;
                    plugin_dir = p_dir;
                    plugin_file = p_file;
                    plugin_found = plugin_file.exists();
                    break;
                }
            }
        }

        if installed {
            migrate_legacy_plugin_files(&plugin_dir, &user_data_dir);
        }

        let is_running = if installed {
            is_process_running(exe_stem)
        } else {
            false
        };

        let binary_name = plugin_file
            .file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("NismaraTracker.dll");

        let mut plugin_outdated = false;
        if plugin_found {
            if let Some(src) = find_bundled_plugin_source(binary_name) {
                plugin_outdated = is_plugin_binary_outdated(&src, &plugin_file);
            }
        }

        result.push(GameInfo {
            id: id.to_string(),
            name: name.to_string(),
            steam_app_id: app_id,
            is_installed: installed,
            game_path: game_root.to_string_lossy().to_string(),
            exe_path: exe_file.to_string_lossy().to_string(),
            plugin_dir: plugin_dir.to_string_lossy().to_string(),
            plugin_installed: plugin_found,
            plugin_path: plugin_file.to_string_lossy().to_string(),
            user_data_dir: user_data_dir.to_string_lossy().to_string(),
            config_path: config_path.to_string_lossy().to_string(),
            is_running,
            plugin_outdated,
        });
    }

    // Append multiplayer launchers
    result.push(detect_truckersmp(custom_truckersmp_path));
    result.push(detect_haulmp(custom_haulmp_path));

    result
}

fn read_kv_config(path: &Path) -> BTreeMap<String, String> {
    let mut map = BTreeMap::new();
    if let Ok(content) = fs::read_to_string(path) {
        for line in content.lines() {
            let trimmed = line.trim();
            if trimmed.is_empty() || trimmed.starts_with('#') || trimmed.starts_with(';') {
                continue;
            }
            if let Some(sep) = trimmed.find('=') {
                let k = trimmed[..sep].trim().to_string();
                let v = trimmed[sep + 1..].trim().to_string();
                map.insert(k, v);
            }
        }
    }
    map
}

fn serialize_clean_kv_config(existing: &BTreeMap<String, String>) -> String {
    let get = |key: &str, default: &str| -> String {
        existing
            .get(key)
            .cloned()
            .unwrap_or_else(|| default.to_string())
    };
    let mut out = format!(
        "# Nismara Companion Configuration\n\
         steam_id={}\n\
         toggle_hotkey_vk={}\n\
         toggle_hotkey_mod={}\n\
         toggle_controller_bind={}\n\
         toggle_controller_label={}\n\
         overlay_start_visible={}\n\
         lockscreen_wallpaper={}\n\
         homescreen_wallpaper={}\n\
         phone_frame_color={}\n\
         auto_lock_on_close={}\n\
         phone_pos_x={}\n\
         phone_pos_y={}\n\
         discord_rpc_enabled={}\n\
         ets2_home_dir={}\n\
         ats_home_dir={}\n",
        get("steam_id", ""),
        get("toggle_hotkey_vk", "122"),
        get("toggle_hotkey_mod", "0"),
        get("toggle_controller_bind", ""),
        get("toggle_controller_label", ""),
        get("overlay_start_visible", "0"),
        get("lockscreen_wallpaper", "preset:ultramarine"),
        get("homescreen_wallpaper", "preset:midnight"),
        get("phone_frame_color", "0"),
        get("auto_lock_on_close", "1"),
        get("phone_pos_x", "-1"),
        get("phone_pos_y", "-1"),
        get("discord_rpc_enabled", "1"),
        get("ets2_home_dir", ""),
        get("ats_home_dir", "")
    );

    // Radio settings are written by both the Companion and the in-game plugin.
    let radio_defaults: [(&str, &str); 10] = [
        ("radio_enabled", "0"),
        ("radio_volume", "0.500"),
        ("radio_input_device", ""),
        ("radio_output_device", ""),
        ("radio_channel", "Global"),
        ("radio_ptt_vk", "86"),
        ("radio_ptt_mod", "0"),
        ("radio_ptt_controller_bind", ""),
        ("radio_ptt_controller_label", ""),
        ("radio_server", ""),
    ];
    let mut known: Vec<String> = Vec::new();
    for (key, default) in radio_defaults {
        known.push(key.to_string());
        out.push_str(&format!("{key}={}\n", get(key, default)));
    }

    // Keep any key we do not know about (written by another component).
    for key in [
        "steam_id", "toggle_hotkey_vk", "toggle_hotkey_mod", "toggle_controller_bind",
        "toggle_controller_label", "overlay_start_visible", "lockscreen_wallpaper",
        "homescreen_wallpaper", "phone_frame_color", "auto_lock_on_close", "phone_pos_x",
        "phone_pos_y", "discord_rpc_enabled", "ets2_home_dir", "ats_home_dir",
    ] {
        known.push(key.to_string());
    }
    for (key, value) in existing {
        if key == "radio_password" {
            continue; // obsolete: credentials now come from the tracker token endpoint
        }
        if !known.iter().any(|k| k == key) {
            out.push_str(&format!("{key}={value}\n"));
        }
    }

    out
}

fn write_clean_kv_config(path: &Path, rpc_override: Option<bool>) -> Result<(), String> {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent)
            .map_err(|e| format!("Gagal membuat folder konfigurasi {:?}: {}", parent, e))?;
        let wallpapers = parent.join("wallpapers");
        let _ = fs::create_dir_all(wallpapers);
    }

    let mut existing = read_kv_config(path);
    if let Some(rpc) = rpc_override {
        existing.insert(
            "discord_rpc_enabled".to_string(),
            if rpc { "1" } else { "0" }.to_string(),
        );
    }
    let serialized = serialize_clean_kv_config(&existing);
    fs::write(path, serialized).map_err(|e| format!("Gagal menyimpan {:?}: {}", path, e))
}

fn update_companion_config_kv<F: FnOnce(&mut BTreeMap<String, String>)>(mutate: F) -> Result<(), String> {
    let data_dir = get_companion_data_dir();
    let cfg_path = data_dir.join("config.dat");
    let _ = fs::create_dir_all(data_dir.join("wallpapers"));
    let mut kv = read_kv_config(&cfg_path);
    mutate(&mut kv);
    let serialized = serialize_clean_kv_config(&kv);
    fs::write(&cfg_path, serialized).map_err(|e| format!("Gagal menyimpan konfigurasi: {}", e))
}

#[derive(Serialize)]
struct GameHomeDirsPayload {
    ets2_custom_home: String,
    ats_custom_home: String,
    ets2_effective_home: String,
    ats_effective_home: String,
    ets2_home_valid: bool,
    ats_home_valid: bool,
}

fn build_game_home_dirs_payload() -> GameHomeDirsPayload {
    let cfg_path = get_companion_data_dir().join("config.dat");
    let map = read_kv_config(&cfg_path);
    let ets2_custom = map.get("ets2_home_dir").cloned().unwrap_or_default();
    let ats_custom = map.get("ats_home_dir").cloned().unwrap_or_default();

    let ets2_eff = get_primary_game_user_dir("ets2");
    let ats_eff = get_primary_game_user_dir("ats");

    let is_valid_home = |p: &Path| {
        p.exists()
            && p.is_dir()
            && (p.join("config.cfg").exists()
                || p.join("game.log.txt").exists()
                || p.join("profiles").exists()
                || p.join("steam_profiles").exists())
    };

    GameHomeDirsPayload {
        ets2_custom_home: ets2_custom,
        ats_custom_home: ats_custom,
        ets2_effective_home: ets2_eff.to_string_lossy().to_string(),
        ats_effective_home: ats_eff.to_string_lossy().to_string(),
        ets2_home_valid: is_valid_home(&ets2_eff),
        ats_home_valid: is_valid_home(&ats_eff),
    }
}

#[tauri::command]
fn get_game_home_dirs() -> GameHomeDirsPayload {
    build_game_home_dirs_payload()
}

#[tauri::command]
fn save_game_home_dirs(ets2_home_dir: String, ats_home_dir: String) -> Result<GameHomeDirsPayload, String> {
    let ets2_h = ets2_home_dir.trim().to_string();
    let ats_h = ats_home_dir.trim().to_string();
    update_companion_config_kv(|kv| {
        kv.insert("ets2_home_dir".to_string(), ets2_h.clone());
        kv.insert("ats_home_dir".to_string(), ats_h.clone());
    })?;
    companion_log(
        "INFO ",
        &format!(
            "Saved Game Home Directories -> ETS2: '{}' | ATS: '{}'",
            if ets2_h.is_empty() { "<auto>" } else { &ets2_h },
            if ats_h.is_empty() { "<auto>" } else { &ats_h }
        ),
    );
    Ok(build_game_home_dirs_payload())
}

fn read_sealed_session_token() -> Option<String> {
    let sess_path = get_companion_data_dir().join("session.dat");
    let content = fs::read_to_string(&sess_path).ok()?;
    security::unprotect_token(&content)
}

fn write_sealed_session_token(driver_token: &str) -> Result<(), String> {
    let data_dir = get_companion_data_dir();
    let sess_path = data_dir.join("session.dat");
    let clean_token = driver_token.trim();
    if clean_token.is_empty() {
        let _ = fs::remove_file(&sess_path);
        companion_log("INFO ", "Driver session cleared (logout).");
    } else {
        let sealed = security::protect_token(clean_token)?;
        fs::write(&sess_path, format!("{}\n", sealed))
            .map_err(|e| format!("Gagal menyimpan sesi terenkripsi {:?}: {}", sess_path, e))?;
        companion_log("INFO ", "Driver session sealed (DPAPI) in centralized data/session.dat.");
    }
    let cfg_path = data_dir.join("config.dat");
    write_clean_kv_config(&cfg_path, None)
}

fn resolve_driver_token_with_migration() -> String {
    migrate_legacy_documents_storage();

    let cfg_path = get_companion_data_dir().join("config.dat");
    if let Some(tok) = read_sealed_session_token() {
        let map = read_kv_config(&cfg_path);
        if map.contains_key("driver_token") || map.contains_key("api_base_url") {
            let _ = write_clean_kv_config(&cfg_path, None);
        }
        return tok;
    }

    // Legacy plaintext migration from data/config.dat -> DPAPI data/session.dat
    let map = read_kv_config(&cfg_path);
    if let Some(t) = map.get("driver_token") {
        let trimmed = t.trim();
        if !trimmed.is_empty() {
            let _ = write_sealed_session_token(trimmed);
            return trimmed.to_string();
        }
    }

    String::new()
}

#[tauri::command]
async fn get_plugin_config() -> Result<PluginConfigPayload, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let data_cfg = get_companion_data_dir().join("config.dat");
        let token = resolve_driver_token_with_migration();
        let has_token = !token.is_empty();
        let token_preview = security::mask_token_preview(&token);

        PluginConfigPayload {
            has_token,
            token_preview,
            ets2_config_path: data_cfg.to_string_lossy().to_string(),
            ats_config_path: data_cfg.to_string_lossy().to_string(),
        }
    })
    .await
    .map_err(|e| format!("Failed to read plugin config: {}", e))
}

#[tauri::command]
async fn save_plugin_config(
    driver_token: Option<String>,
) -> Result<PluginConfigPayload, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let target_token = match driver_token {
            Some(tok) => tok.trim().to_string(),
            None => resolve_driver_token_with_migration(),
        };

        write_sealed_session_token(&target_token)?;

        let data_cfg = get_companion_data_dir().join("config.dat");
        Ok(PluginConfigPayload {
            has_token: !target_token.is_empty(),
            token_preview: security::mask_token_preview(&target_token),
            ets2_config_path: data_cfg.to_string_lossy().to_string(),
            ats_config_path: data_cfg.to_string_lossy().to_string(),
        })
    })
    .await
    .map_err(|e| format!("Failed to save plugin config: {}", e))?
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct DiscordLoginInitPayload {
    pub session_id: String,
    pub auth_url: String,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct DiscordLoginPollPayload {
    pub status: String,
    pub driver_name: Option<String>,
    pub has_token: bool,
    pub error_code: Option<String>,
    pub discord_invite_url: Option<String>,
    pub message: Option<String>,
}

#[tauri::command]
async fn start_discord_login() -> Result<DiscordLoginInitPayload, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let resp = security::perform_signed_http(
            "POST",
            "/api/tracker/auth/discord/init",
            Some("{}"),
            None,
            env!("CARGO_PKG_VERSION"),
            None,
        )?;
        let parsed: serde_json::Value = serde_json::from_str(&resp.body)
            .map_err(|_| format!("Respon server tidak valid (HTTP {})", resp.status))?;

        if resp.status >= 400 || !parsed.get("success").and_then(|v| v.as_bool()).unwrap_or(false) {
            let msg = parsed
                .get("error")
                .and_then(|v| v.as_str())
                .unwrap_or("Gagal memulai login Discord");
            return Err(msg.to_string());
        }

        let session_id = parsed
            .get("sessionId")
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_string();
        let auth_url = parsed
            .get("authUrl")
            .and_then(|v| v.as_str())
            .unwrap_or("")
            .to_string();

        if session_id.is_empty() || auth_url.is_empty() {
            return Err("Server tidak mengembalikan link otorisasi Discord.".to_string());
        }

        let _ = tauri_plugin_opener::open_url(&auth_url, None::<&str>);

        Ok(DiscordLoginInitPayload {
            session_id,
            auth_url,
        })
    })
    .await
    .map_err(|e| format!("Failed to start Discord login: {}", e))?
}

#[tauri::command]
async fn poll_discord_login(
    session_id: String,
    window: tauri::WebviewWindow,
) -> Result<DiscordLoginPollPayload, String> {
    let result = tauri::async_runtime::spawn_blocking(move || {
        let body = serde_json::json!({ "sessionId": session_id }).to_string();
        let resp = security::perform_signed_http(
            "POST",
            "/api/tracker/auth/discord/poll",
            Some(&body),
            None,
            env!("CARGO_PKG_VERSION"),
            None,
        )?;
        let parsed: serde_json::Value = serde_json::from_str(&resp.body)
            .map_err(|_| format!("Respon poll tidak valid (HTTP {})", resp.status))?;

        if resp.status >= 400 || !parsed.get("success").and_then(|v| v.as_bool()).unwrap_or(false) {
            let msg = parsed
                .get("error")
                .and_then(|v| v.as_str())
                .unwrap_or("Gagal memeriksa status login Discord");
            return Err(msg.to_string());
        }

        let status = parsed
            .get("status")
            .and_then(|v| v.as_str())
            .unwrap_or("pending")
            .to_string();

        if status == "completed" {
            let raw_token = parsed
                .get("token")
                .and_then(|v| v.as_str())
                .unwrap_or("")
                .trim()
                .to_string();
            let driver_name = parsed
                .get("driverName")
                .and_then(|v| v.as_str())
                .map(|s| s.to_string());

            if raw_token.is_empty() {
                return Err("Token sesi tidak diterima dari server.".to_string());
            }

            // Seal token directly into centralized DPAPI data/session.dat (never exposed to JS)
            write_sealed_session_token(&raw_token)?;
            companion_log(
                "INFO ",
                &format!(
                    "Discord OAuth2 Login OK: {}",
                    driver_name.as_deref().unwrap_or("Driver")
                ),
            );

            return Ok(DiscordLoginPollPayload {
                status: "completed".to_string(),
                driver_name,
                has_token: true,
                error_code: None,
                discord_invite_url: None,
                message: None,
            });
        }

        if status == "rejected" {
            companion_log("WARN ", "Discord OAuth2 Login rejected: account is not an active Nismara driver.");
        }

        Ok(DiscordLoginPollPayload {
            status,
            driver_name: None,
            has_token: false,
            error_code: parsed.get("errorCode").and_then(|v| v.as_str()).map(|s| s.to_string()),
            discord_invite_url: parsed
                .get("discordInviteUrl")
                .and_then(|v| v.as_str())
                .map(|s| s.to_string()),
            message: parsed.get("message").and_then(|v| v.as_str()).map(|s| s.to_string()),
        })
    })
    .await
    .map_err(|e| format!("Failed to poll Discord login: {}", e))??;

    if result.status == "completed" || result.status == "rejected" {
        set_windows_efficiency_mode(false);
        let _ = window.show();
        let _ = window.unminimize();
        let _ = window.set_focus();
        let _ = window.emit("companion-visibility", true);
    }

    Ok(result)
}

#[tauri::command]
async fn get_rpc_setting() -> Result<bool, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let cfg = get_companion_data_dir().join("config.dat");
        let map = read_kv_config(&cfg);
        if let Some(val) = map.get("discord_rpc_enabled") {
            let v = val.trim().to_lowercase();
            return !(v == "0" || v == "false" || v == "off");
        }
        true
    })
    .await
    .map_err(|e| format!("Failed to read RPC setting: {}", e))
}

#[tauri::command]
async fn set_rpc_setting(enabled: bool) -> Result<bool, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let cfg_path = get_companion_data_dir().join("config.dat");
        write_clean_kv_config(&cfg_path, Some(enabled))?;
        companion_log(
            "INFO ",
            &format!("Discord Rich Presence setting updated: {}", if enabled { "ON" } else { "OFF" }),
        );
        Ok(enabled)
    })
    .await
    .map_err(|e| format!("Failed to save RPC setting: {}", e))?
}

#[tauri::command]
fn open_logs_folder() -> Result<(), String> {
    let dir = get_companion_logs_dir();
    #[cfg(target_os = "windows")]
    {
        std::process::Command::new("explorer")
            .arg(&dir)
            .spawn()
            .map_err(|e| format!("Gagal membuka folder log: {}", e))?;
        return Ok(());
    }
    #[cfg(not(target_os = "windows"))]
    {
        tauri_plugin_opener::open_path(&dir, None::<&str>)
            .map_err(|e| format!("Gagal membuka folder log: {}", e))
    }
}

fn detect_running_game_name() -> Option<&'static str> {
    if is_process_running("eurotrucks2") {
        Some("Euro Truck Simulator 2")
    } else if is_process_running("amtrucks") {
        Some("American Truck Simulator")
    } else {
        None
    }
}

#[tauri::command]
async fn fetch_driver_profile() -> Result<serde_json::Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let token = resolve_driver_token_with_migration();
        if token.trim().is_empty() {
            return Err("Token driver belum dikonfigurasi.".to_string());
        }
        let active_game = detect_running_game_name();
        let resp = security::perform_signed_http(
            "GET",
            "/api/tracker/me",
            None,
            Some(&token),
            env!("CARGO_PKG_VERSION"),
            active_game,
        )?;
        let mut parsed: serde_json::Value = serde_json::from_str(&resp.body)
            .map_err(|_| format!("Respon server tidak valid (HTTP {})", resp.status))?;
        if resp.status >= 400 {
            let msg = parsed
                .get("error")
                .and_then(|v| v.as_str())
                .unwrap_or("Autentikasi gagal");
            return Err(msg.to_string());
        }
        let data_dir = get_companion_data_dir();
        job_sync::hydrate_ongoing_job_from_local_vault(&mut parsed, &data_dir, &token);
        Ok(parsed)
    })
    .await
    .map_err(|e| format!("Failed to fetch profile: {}", e))?
}

#[tauri::command]
async fn fetch_tracker_version() -> Result<serde_json::Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let resp = security::perform_signed_http(
            "GET",
            "/api/tracker/version",
            None,
            None,
            env!("CARGO_PKG_VERSION"),
            None,
        )?;
        serde_json::from_str::<serde_json::Value>(&resp.body)
            .map_err(|_| format!("Respon versi tidak valid (HTTP {})", resp.status))
    })
    .await
    .map_err(|e| format!("Failed to check version: {}", e))?
}

#[tauri::command]
async fn fetch_tracker_news(force_refresh: bool) -> Result<serde_json::Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let token = resolve_driver_token_with_migration();
        let endpoint = if force_refresh {
            "/api/tracker/news?refresh=1"
        } else {
            "/api/tracker/news"
        };
        let tok_opt = if token.is_empty() { None } else { Some(token.as_str()) };
        let resp = security::perform_signed_http(
            "GET",
            endpoint,
            None,
            tok_opt,
            env!("CARGO_PKG_VERSION"),
            None,
        )?;
        if resp.status >= 400 {
            return Err(format!("HTTP {}", resp.status));
        }
        serde_json::from_str::<serde_json::Value>(&resp.body)
            .map_err(|_| "Respon berita tidak valid".to_string())
    })
    .await
    .map_err(|e| format!("Failed to fetch news: {}", e))?
}

#[tauri::command]
async fn fetch_tracker_events() -> Result<serde_json::Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let token = resolve_driver_token_with_migration();
        let tok_opt = if token.is_empty() { None } else { Some(token.as_str()) };
        let resp = security::perform_signed_http(
            "GET",
            "/api/tracker/events",
            None,
            tok_opt,
            env!("CARGO_PKG_VERSION"),
            None,
        )?;
        if resp.status >= 400 {
            return Err(format!("Server status {}", resp.status));
        }
        serde_json::from_str::<serde_json::Value>(&resp.body)
            .map_err(|_| "Respon event tidak valid".to_string())
    })
    .await
    .map_err(|e| format!("Failed to fetch events: {}", e))?
}

#[tauri::command]
async fn fetch_tracker_changelog(fresh: Option<bool>) -> Result<serde_json::Value, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let token = resolve_driver_token_with_migration();
        let tok_opt = if token.is_empty() { None } else { Some(token.as_str()) };
        let path = if fresh.unwrap_or(false) {
            "/api/tracker/changelog?fresh=1"
        } else {
            "/api/tracker/changelog"
        };
        let resp = security::perform_signed_http(
            "GET",
            path,
            None,
            tok_opt,
            env!("CARGO_PKG_VERSION"),
            None,
        )?;
        if resp.status >= 400 {
            return Err(format!("Server status {}", resp.status));
        }
        serde_json::from_str::<serde_json::Value>(&resp.body)
            .map_err(|_| "Respon changelog tidak valid".to_string())
    })
    .await
    .map_err(|e| format!("Failed to fetch changelog: {}", e))?
}

#[tauri::command]
async fn get_system_status(
    custom_ets2_path: Option<String>,
    custom_ats_path: Option<String>,
    custom_truckersmp_path: Option<String>,
    custom_haulmp_path: Option<String>,
) -> Result<SystemStatus, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let steam_path_opt = get_steam_path();
        let steam_installed = steam_path_opt.is_some();
        let steam_path_str = steam_path_opt
            .as_ref()
            .map(|p| p.to_string_lossy().to_string())
            .unwrap_or_default();

        let libraries = if let Some(ref sp) = steam_path_opt {
            get_all_steam_library_folders(sp)
        } else {
            Vec::new()
        };

        let games = detect_games(
            &libraries,
            custom_ets2_path.as_deref(),
            custom_ats_path.as_deref(),
            custom_truckersmp_path.as_deref(),
            custom_haulmp_path.as_deref(),
        );

        SystemStatus {
            companion_version: env!("CARGO_PKG_VERSION").to_string(),
            plugin_version: plugin_updater::get_active_plugin_version(),
            os_platform: std::env::consts::OS.to_string(),
            steam_installed,
            steam_path: steam_path_str,
            games,
            gatekeeper_active: true,
        }
    })
    .await
    .map_err(|e| format!("Failed to query system status: {}", e))
}

#[tauri::command]
async fn install_plugin(
    game_id: String,
    custom_game_path: Option<String>,
) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let steam_path_opt = get_steam_path();
        let libraries = if let Some(ref sp) = steam_path_opt {
            get_all_steam_library_folders(sp)
        } else {
            Vec::new()
        };

        let custom_ets2 = if game_id == "ets2" {
            custom_game_path.as_deref()
        } else {
            None
        };
        let custom_ats = if game_id == "ats" {
            custom_game_path.as_deref()
        } else {
            None
        };

        let games = detect_games(&libraries, custom_ets2, custom_ats, None, None);

        let target_game = games
            .into_iter()
            .find(|g| g.id == game_id)
            .ok_or_else(|| {
                format!(
                    "Game '{}' belum terdeteksi. Silakan tentukan direktori game di Settings.",
                    game_id
                )
            })?;

        if !target_game.is_installed {
            return Err(format!(
                "Direktori {} tidak valid atau executable game tidak ditemukan.",
                target_game.name
            ));
        }

        let target_plugin_file = PathBuf::from(&target_game.plugin_path);
        let binary_name = target_plugin_file
            .file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("NismaraTracker.dll");

        let src = find_bundled_plugin_source(binary_name).ok_or_else(|| {
            format!(
                "Source binary '{}' tidak ditemukan dalam paket companion.",
                binary_name
            )
        })?;

        let dest_dir = PathBuf::from(&target_game.plugin_dir);
        if !dest_dir.exists() {
            fs::create_dir_all(&dest_dir)
                .map_err(|e| format!("Gagal membuat direktori plugins: {}", e))?;
        }

        fs::copy(&src, &target_plugin_file).map_err(|e| {
            format!(
                "Gagal menyalin {} (game mungkin sedang berjalan dan me-lock file): {}",
                binary_name, e
            )
        })?;

        // Ensure any old config/wallpapers in plugins/ are migrated to Documents/<Game>/
        let user_data_dir = PathBuf::from(&target_game.user_data_dir);
        migrate_legacy_plugin_files(&dest_dir, &user_data_dir);

        Ok(format!(
            "Berhasil memasang {} ke {}!",
            binary_name, target_game.name
        ))
    })
    .await
    .map_err(|e| format!("Install plugin error: {}", e))?
}

fn sync_plugins_to_games_blocking(
    custom_ets2_path: Option<&str>,
    custom_ats_path: Option<&str>,
) -> (Vec<String>, Vec<String>) {
    let steam_path_opt = get_steam_path();
    let libraries = if let Some(ref sp) = steam_path_opt {
        get_all_steam_library_folders(sp)
    } else {
        Vec::new()
    };

    let games = detect_games(&libraries, custom_ets2_path, custom_ats_path, None, None);

    let mut reports = Vec::new();
    let mut warnings = Vec::new();
    let mut installed_game_count = 0usize;

    for game in games {
        if !game.is_installed || game.plugin_path.is_empty() {
            continue;
        }
        installed_game_count += 1;

        let binary_name = Path::new(&game.plugin_path)
            .file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("NismaraTracker.dll");

        let Some(src) = find_bundled_plugin_source(binary_name) else {
            let msg = format!("{}: File tracker sumber tidak ditemukan.", game.name);
            companion_log("WARN ", &format!("[PLUGIN SYNC] {}", msg));
            warnings.push(msg);
            continue;
        };

        if game.is_running {
            if game.plugin_outdated || !game.plugin_installed {
                let msg = format!(
                    "{}: Game sedang berjalan. Tutup game lalu sync ulang tracker.",
                    game.name
                );
                companion_log("WARN ", &format!("[PLUGIN SYNC] {}", msg));
                warnings.push(msg);
            }
            continue;
        }

        if !game.plugin_installed || game.plugin_outdated {
            let dest_dir = PathBuf::from(&game.plugin_dir);
            let dest_file = PathBuf::from(&game.plugin_path);
            if let Err(e) = fs::create_dir_all(&dest_dir) {
                let msg = format!("{}: Gagal membuat folder plugins.", game.name);
                companion_log("WARN ", &format!("[PLUGIN SYNC] {} ({})", msg, e));
                warnings.push(msg);
                continue;
            }

            match fs::copy(&src, &dest_file) {
                Ok(_) => {
                    let user_data_dir = PathBuf::from(&game.user_data_dir);
                    migrate_legacy_plugin_files(&dest_dir, &user_data_dir);
                    let msg = format!("{}: Tracker in-game berhasil di-sync ke versi terbaru.", game.name);
                    companion_log("INFO ", &format!("[PLUGIN SYNC] {}", msg));
                    reports.push(msg);
                }
                Err(e) => {
                    let msg = format!(
                        "{}: Gagal menyalin file tracker. Pastikan game sudah ditutup.",
                        game.name
                    );
                    companion_log("WARN ", &format!("[PLUGIN SYNC] {} ({})", msg, e));
                    warnings.push(msg);
                }
            }
        }
    }

    if installed_game_count == 0 {
        let msg = "Folder game ETS2/ATS belum terdeteksi. Atur lokasi folder game di menu Settings lalu klik Sync Tracker.".to_string();
        companion_log("WARN ", &format!("[PLUGIN SYNC] {}", msg));
        warnings.push(msg);
    }

    (reports, warnings)
}

#[tauri::command]
async fn auto_sync_plugins(
    custom_ets2_path: Option<String>,
    custom_ats_path: Option<String>,
) -> Result<Vec<String>, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let (mut reports, warnings) =
            sync_plugins_to_games_blocking(custom_ets2_path.as_deref(), custom_ats_path.as_deref());
        reports.extend(warnings);
        Ok(reports)
    })
    .await
    .map_err(|e| format!("Auto sync error: {}", e))?
}

#[tauri::command]
async fn check_plugin_update() -> Result<plugin_updater::PluginUpdateCheck, String> {
    tauri::async_runtime::spawn_blocking(plugin_updater::check_plugin_update_blocking)
        .await
        .map_err(|_| "Gagal mengecek update tracker.".to_string())?
}

#[tauri::command]
async fn apply_plugin_update(
    custom_ets2_path: Option<String>,
    custom_ats_path: Option<String>,
) -> Result<plugin_updater::PluginApplyResult, String> {
    let (version, web_ui_updated) =
        tauri::async_runtime::spawn_blocking(plugin_updater::apply_plugin_update_blocking)
            .await
            .map_err(|_| "Gagal memasang update tracker.".to_string())??;

    let (sync_reports, sync_warnings) = tauri::async_runtime::spawn_blocking(move || {
        sync_plugins_to_games_blocking(custom_ets2_path.as_deref(), custom_ats_path.as_deref())
    })
    .await
    .map_err(|_| "Gagal melakukan sync tracker ke folder game.".to_string())?;

    Ok(plugin_updater::PluginApplyResult {
        updated: true,
        version,
        web_ui_updated,
        sync_reports,
        sync_warnings,
    })
}

#[tauri::command]
async fn check_system_prereqs() -> Result<system_prereqs::SystemPrereqStatus, String> {
    tauri::async_runtime::spawn_blocking(system_prereqs::check_system_prereqs_blocking)
        .await
        .map_err(|_| "Gagal memeriksa komponen sistem.".to_string())
}

#[tauri::command]
async fn install_vc_redist() -> Result<system_prereqs::InstallPrereqResult, String> {
    tauri::async_runtime::spawn_blocking(system_prereqs::install_vc_redist_blocking)
        .await
        .map_err(|_| "Gagal memasang komponen sistem.".to_string())?
}

#[tauri::command]
fn select_executable_file(title: String) -> Option<String> {
    rfd::FileDialog::new()
        .set_title(&title)
        .add_filter("Aplikasi Executable (*.exe)", &["exe"])
        .pick_file()
        .map(|p| p.to_string_lossy().to_string())
}

#[tauri::command]
fn select_directory(title: String) -> Option<String> {
    rfd::FileDialog::new()
        .set_title(&title)
        .pick_folder()
        .map(|p| p.to_string_lossy().to_string())
}

static ALLOW_APP_EXIT: AtomicBool = AtomicBool::new(false);
static EFFICIENCY_MODE_ACTIVE: AtomicBool = AtomicBool::new(false);
static DESIRED_EFFICIENCY_MODE: AtomicBool = AtomicBool::new(false);
static RADIO_AUDIO_ACTIVE: AtomicBool = AtomicBool::new(false);

pub(crate) fn set_radio_audio_active(active: bool) {
    let prev = RADIO_AUDIO_ACTIVE.swap(active, Ordering::SeqCst);
    if prev != active {
        apply_effective_windows_efficiency_mode();
    }
}

fn set_windows_efficiency_mode(desired: bool) {
    DESIRED_EFFICIENCY_MODE.store(desired, Ordering::SeqCst);
    apply_effective_windows_efficiency_mode();
}

#[cfg(target_os = "windows")]
#[link(name = "kernel32")]
unsafe extern "system" {
    fn SetProcessWorkingSetSize(
        h_process: windows_sys::Win32::Foundation::HANDLE,
        dw_minimum_working_set_size: usize,
        dw_maximum_working_set_size: usize,
    ) -> i32;
}

/// Toggle Windows 11 Efficiency Mode (EcoQoS / green leaf in Task Manager)
/// by combining ProcessPowerThrottling (ExecutionSpeed) + IDLE_PRIORITY_CLASS.
/// Automatically suspended while real-time Radio audio is active so voice never crackles.
#[cfg(target_os = "windows")]
fn apply_effective_windows_efficiency_mode() {
    use windows_sys::Win32::System::Threading::{
        GetCurrentProcess, ProcessPowerThrottling, SetPriorityClass, SetProcessInformation,
        IDLE_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS, PROCESS_POWER_THROTTLING_CURRENT_VERSION,
        PROCESS_POWER_THROTTLING_EXECUTION_SPEED, PROCESS_POWER_THROTTLING_STATE,
    };

    let enabled = DESIRED_EFFICIENCY_MODE.load(Ordering::SeqCst)
        && !RADIO_AUDIO_ACTIVE.load(Ordering::SeqCst);
    let prev = EFFICIENCY_MODE_ACTIVE.swap(enabled, Ordering::SeqCst);
    if prev == enabled {
        return;
    }

    unsafe {
        let handle = GetCurrentProcess();
        let throttling = PROCESS_POWER_THROTTLING_STATE {
            Version: PROCESS_POWER_THROTTLING_CURRENT_VERSION,
            ControlMask: PROCESS_POWER_THROTTLING_EXECUTION_SPEED,
            StateMask: if enabled {
                PROCESS_POWER_THROTTLING_EXECUTION_SPEED
            } else {
                0
            },
        };

        let _ = SetProcessInformation(
            handle,
            ProcessPowerThrottling,
            &throttling as *const _ as *const std::ffi::c_void,
            std::mem::size_of::<PROCESS_POWER_THROTTLING_STATE>() as u32,
        );

        let priority = if enabled {
            IDLE_PRIORITY_CLASS
        } else {
            NORMAL_PRIORITY_CLASS
        };
        let _ = SetPriorityClass(handle, priority);

        if enabled {
            // Ask Windows Memory Manager to trim unused working set pages while sleeping in tray
            let _ = SetProcessWorkingSetSize(handle, usize::MAX, usize::MAX);
        }
    }

    companion_log(
        "INFO ",
        if enabled {
            "Windows Efficiency Mode ENABLED (EcoQoS + Idle Priority + Working Set Trimmed)."
        } else if RADIO_AUDIO_ACTIVE.load(Ordering::SeqCst) {
            "Windows Efficiency Mode PAUSED (Normal Priority for active Radio audio)."
        } else {
            "Windows Efficiency Mode DISABLED (Normal Priority restored)."
        },
    );
}

#[cfg(not(target_os = "windows"))]
fn apply_effective_windows_efficiency_mode() {
    let enabled = DESIRED_EFFICIENCY_MODE.load(Ordering::SeqCst)
        && !RADIO_AUDIO_ACTIVE.load(Ordering::SeqCst);
    EFFICIENCY_MODE_ACTIVE.store(enabled, Ordering::SeqCst);
}

#[cfg(target_os = "windows")]
fn trim_process_working_set() {
    use windows_sys::Win32::System::Threading::GetCurrentProcess;
    unsafe {
        let _ = SetProcessWorkingSetSize(GetCurrentProcess(), usize::MAX, usize::MAX);
    }
}

#[cfg(not(target_os = "windows"))]
fn trim_process_working_set() {}

/// Destroy the WebView2 UI window so all msedgewebview2.exe child processes exit (0 MB RAM),
/// while keeping the Rust process, System Tray icon, and Win32 Gatekeeper Mutex alive.
fn enter_tray_sleep_mode(window: &tauri::WebviewWindow) {
    let _ = window.emit("companion-visibility", false);
    companion_log("INFO ", "Entering Ultra-Low-Power Tray Mode (destroying WebView2 window).");
    let _ = window.destroy();
    set_windows_efficiency_mode(true);
}

/// Deferred variant for IPC commands (hide_to_tray, launch_client) so the Ok(...) response
/// cleanly reaches the frontend before WebView2 tears down.
fn enter_tray_sleep_mode_delayed(window: tauri::WebviewWindow) {
    let _ = window.emit("companion-visibility", false);
    std::thread::spawn(move || {
        std::thread::sleep(Duration::from_millis(160));
        companion_log("INFO ", "Entering Ultra-Low-Power Tray Mode (destroying WebView2 window).");
        let _ = window.destroy();
        set_windows_efficiency_mode(true);
    });
}

/// Wake up from Tray Mode: disable Efficiency Mode and either restore or freshly recreate
/// the `"main"` WebviewWindow from `tauri.conf.json`.
fn open_or_restore_main_window(app: &tauri::AppHandle) {
    set_windows_efficiency_mode(false);

    if let Some(w) = app.get_webview_window("main") {
        let _ = w.show();
        let _ = w.unminimize();
        let _ = w.set_focus();
        let _ = w.emit("companion-visibility", true);
        return;
    }

    if let Some(win_cfg) = app.config().app.windows.first().cloned() {
        match tauri::WebviewWindowBuilder::from_config(app, &win_cfg) {
            Ok(builder) => match builder.build() {
                Ok(w) => {
                    let _ = w.show();
                    let _ = w.set_focus();
                    companion_log("INFO ", "Recreated main WebView2 window from Tray Mode.");
                }
                Err(e) => {
                    companion_log("ERROR", &format!("Failed to build recreated main window: {}", e));
                }
            },
            Err(e) => {
                companion_log("ERROR", &format!("Failed to prepare main window config: {}", e));
            }
        }
    }
}

#[tauri::command]
fn is_window_active(window: tauri::WebviewWindow) -> bool {
    let visible = window.is_visible().unwrap_or(false);
    let minimized = window.is_minimized().unwrap_or(false);
    visible && !minimized
}

#[tauri::command]
fn hide_to_tray(window: tauri::WebviewWindow) -> Result<(), String> {
    enter_tray_sleep_mode_delayed(window);
    Ok(())
}

#[tauri::command]
fn show_window(window: tauri::WebviewWindow) -> Result<(), String> {
    set_windows_efficiency_mode(false);
    window.show().map_err(|e| e.to_string())?;
    window.unminimize().map_err(|e| e.to_string())?;
    let res = window.set_focus().map_err(|e| e.to_string());
    let _ = window.emit("companion-visibility", true);
    res
}

#[tauri::command]
fn minimize_window(window: tauri::WebviewWindow) -> Result<(), String> {
    set_windows_efficiency_mode(true);
    window.minimize().map_err(|e| e.to_string())
}

#[tauri::command]
fn quit_app(app: tauri::AppHandle) {
    ALLOW_APP_EXIT.store(true, Ordering::SeqCst);
    set_windows_efficiency_mode(false);
    app.exit(0);
}

#[tauri::command]
fn prepare_for_update(allow: bool) {
    ALLOW_APP_EXIT.store(allow, Ordering::SeqCst);
    if allow {
        set_windows_efficiency_mode(false);
        companion_log("INFO ", "Auto-updater unlocked app exit for update installation.");
    }
}

#[tauri::command]
fn launch_client(
    client_id: String,
    custom_path: Option<String>,
    custom_ets2_path: Option<String>,
    custom_ats_path: Option<String>,
    window: tauri::WebviewWindow,
) -> Result<String, String> {
    let eff_ets2 = if client_id == "ets2" {
        custom_path.as_deref().or(custom_ets2_path.as_deref())
    } else {
        custom_ets2_path.as_deref()
    };
    let eff_ats = if client_id == "ats" {
        custom_path.as_deref().or(custom_ats_path.as_deref())
    } else {
        custom_ats_path.as_deref()
    };
    // Ensure latest tracker binary is synced to non-running game plugins/ before launch
    let (_sync_ok, _sync_warn) = sync_plugins_to_games_blocking(eff_ets2, eff_ats);

    match client_id.as_str() {
        "ets2" => {
            if let Some(ref path) = custom_path {
                let trimmed = path.trim();
                if !trimmed.is_empty() && Path::new(trimmed).exists() {
                    std::process::Command::new(trimmed)
                        .spawn()
                        .map_err(|e| format!("Gagal meluncurkan ETS2: {}", e))?;
                } else {
                    let steam_uri = "steam://rungameid/227300";
                    #[cfg(target_os = "windows")]
                    std::process::Command::new("cmd").args(["/c", "start", steam_uri]).spawn().map_err(|e| e.to_string())?;
                }
            } else {
                let steam_uri = "steam://rungameid/227300";
                #[cfg(target_os = "windows")]
                std::process::Command::new("cmd").args(["/c", "start", steam_uri]).spawn().map_err(|e| e.to_string())?;
            }
        }
        "ats" => {
            if let Some(ref path) = custom_path {
                let trimmed = path.trim();
                if !trimmed.is_empty() && Path::new(trimmed).exists() {
                    std::process::Command::new(trimmed)
                        .spawn()
                        .map_err(|e| format!("Gagal meluncurkan ATS: {}", e))?;
                } else {
                    let steam_uri = "steam://rungameid/270880";
                    #[cfg(target_os = "windows")]
                    std::process::Command::new("cmd").args(["/c", "start", steam_uri]).spawn().map_err(|e| e.to_string())?;
                }
            } else {
                let steam_uri = "steam://rungameid/270880";
                #[cfg(target_os = "windows")]
                std::process::Command::new("cmd").args(["/c", "start", steam_uri]).spawn().map_err(|e| e.to_string())?;
            }
        }
        "truckersmp" => {
            let tmp = detect_truckersmp(custom_path.as_deref());
            if tmp.is_installed && !tmp.exe_path.is_empty() {
                std::process::Command::new(&tmp.exe_path)
                    .spawn()
                    .map_err(|e| format!("Gagal meluncurkan TruckersMP: {}", e))?;
            } else {
                return Err("TruckersMP Launcher tidak ditemukan di sistem.".to_string());
            }
        }
        "haulmp" => {
            let hmp = detect_haulmp(custom_path.as_deref());
            if hmp.is_installed && !hmp.exe_path.is_empty() {
                std::process::Command::new(&hmp.exe_path)
                    .spawn()
                    .map_err(|e| format!("Gagal meluncurkan HaulMP: {}", e))?;
            } else {
                return Err("HaulMP Launcher tidak ditemukan di sistem.".to_string());
            }
        }
        _ => return Err(format!("Identifier klien '{}' tidak dikenal", client_id)),
    }

    // Auto enter Ultra-Low-Power Tray Mode (destroy WebView2 + enable Efficiency Mode) when game starts
    companion_log("INFO ", &format!("Launched game/client: {}", client_id));
    enter_tray_sleep_mode_delayed(window);

    Ok(format!("Klien {} berhasil diluncurkan", client_id))
}

#[tauri::command]
async fn get_pending_offline_jobs() -> Result<Vec<job_sync::PendingOfflineJobSummary>, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let data_dir = get_companion_data_dir();
        let token = resolve_driver_token_with_migration();
        job_sync::list_pending_offline_jobs(&data_dir, &token)
    })
    .await
    .map_err(|e| format!("Task join error: {}", e))
}

#[tauri::command]
async fn sync_pending_offline_jobs() -> Result<job_sync::OfflineSyncReport, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let data_dir = get_companion_data_dir();
        let token = resolve_driver_token_with_migration();
        let game_running = is_process_running("eurotrucks2") || is_process_running("amtrucks");
        let report = job_sync::sync_pending_offline_jobs(
            &data_dir,
            &token,
            env!("CARGO_PKG_VERSION"),
            false, // Manual click still guarded by Global\NismaraOutboxSyncLock
            game_running,
        );
        if report.synced > 0 {
            companion_log(
                "INFO ",
                &format!(
                    "Manual offline job sync completed: synced={}, failed={}, quarantined={}, remaining={}",
                    report.synced, report.failed, report.quarantined, report.remaining
                ),
            );
        }
        report
    })
    .await
    .map_err(|e| format!("Task join error: {}", e))
}

#[tauri::command]
fn get_phone_customization() -> customization::PhoneCustomizationState {
    let data_dir = get_companion_data_dir();
    let kv = read_kv_config(&data_dir.join("config.dat"));
    customization::build_customization_state(&data_dir, &kv)
}

#[tauri::command]
fn set_phone_wallpaper(
    target: String,
    spec: String,
) -> Result<customization::PhoneCustomizationState, String> {
    let clean_spec = spec.trim().to_string();
    if clean_spec.is_empty() {
        return Err("Wallpaper tidak valid.".to_string());
    }
    if !clean_spec.starts_with("preset:") && !customization::is_safe_wallpaper_filename(&clean_spec) {
        return Err("Nama file wallpaper tidak valid.".to_string());
    }
    update_companion_config_kv(|kv| {
        if target == "both" || target == "lock" {
            kv.insert("lockscreen_wallpaper".to_string(), clean_spec.clone());
        }
        if target == "both" || target == "home" {
            kv.insert("homescreen_wallpaper".to_string(), clean_spec.clone());
        }
    })?;
    Ok(get_phone_customization())
}

#[tauri::command]
fn import_wallpaper_dialog(
    target: String,
) -> Result<Option<customization::PhoneCustomizationState>, String> {
    let picked = rfd::FileDialog::new()
        .set_title("Pilih Foto Wallpaper Companion Phone")
        .add_filter("Gambar (PNG, JPG, WebP)", &["png", "jpg", "jpeg", "webp"])
        .pick_file();
    let Some(src_path) = picked else {
        return Ok(None);
    };
    let data_dir = get_companion_data_dir();
    let filename = customization::import_wallpaper_from_file(&data_dir, &src_path)?;
    update_companion_config_kv(|kv| {
        if target == "both" || target == "lock" {
            kv.insert("lockscreen_wallpaper".to_string(), filename.clone());
        }
        if target == "both" || target == "home" {
            kv.insert("homescreen_wallpaper".to_string(), filename.clone());
        }
    })?;
    companion_log("INFO ", &format!("Imported custom wallpaper: {}", filename));
    Ok(Some(get_phone_customization()))
}

#[tauri::command]
async fn download_wallpaper_url(
    url: String,
    target: String,
) -> Result<customization::PhoneCustomizationState, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let data_dir = get_companion_data_dir();
        let filename = customization::download_wallpaper_from_https_url(&data_dir, &url)?;
        update_companion_config_kv(|kv| {
            if target == "both" || target == "lock" {
                kv.insert("lockscreen_wallpaper".to_string(), filename.clone());
            }
            if target == "both" || target == "home" {
                kv.insert("homescreen_wallpaper".to_string(), filename.clone());
            }
        })?;
        companion_log("INFO ", &format!("Downloaded custom wallpaper from URL: {}", filename));
        Ok(get_phone_customization())
    })
    .await
    .map_err(|_| "Gagal mengunduh wallpaper.".to_string())?
}

#[tauri::command]
fn delete_custom_wallpaper(
    filename: String,
) -> Result<customization::PhoneCustomizationState, String> {
    if !customization::is_safe_wallpaper_filename(&filename) {
        return Err("Nama file wallpaper tidak valid.".to_string());
    }
    let data_dir = get_companion_data_dir();
    let target_file = data_dir.join("wallpapers").join(&filename);
    if target_file.exists() {
        let _ = fs::remove_file(&target_file);
    }
    update_companion_config_kv(|kv| {
        if kv.get("lockscreen_wallpaper").map(|s| s.as_str()) == Some(filename.as_str()) {
            kv.insert("lockscreen_wallpaper".to_string(), "preset:ultramarine".to_string());
        }
        if kv.get("homescreen_wallpaper").map(|s| s.as_str()) == Some(filename.as_str()) {
            kv.insert("homescreen_wallpaper".to_string(), "preset:midnight".to_string());
        }
    })?;
    Ok(get_phone_customization())
}

#[tauri::command]
async fn list_game_screenshots() -> Result<Vec<customization::GameScreenshotItem>, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let ets2_home = get_primary_game_user_dir("ets2");
        let ats_home = get_primary_game_user_dir("ats");
        Ok(customization::list_recent_game_screenshots(&ets2_home, &ats_home))
    })
    .await
    .map_err(|_| "Gagal memuat daftar screenshot game.".to_string())?
}

#[tauri::command]
fn import_game_screenshot(
    path: String,
    target: String,
) -> Result<customization::PhoneCustomizationState, String> {
    let src = PathBuf::from(path.trim());
    let data_dir = get_companion_data_dir();
    let filename = customization::import_wallpaper_from_file(&data_dir, &src)?;
    update_companion_config_kv(|kv| {
        if target == "both" || target == "lock" {
            kv.insert("lockscreen_wallpaper".to_string(), filename.clone());
        }
        if target == "both" || target == "home" {
            kv.insert("homescreen_wallpaper".to_string(), filename.clone());
        }
    })?;
    Ok(get_phone_customization())
}

#[tauri::command]
fn save_keybind_settings(
    hotkey_vk: i32,
    hotkey_mod: i32,
    controller_bind: String,
    controller_label: String,
) -> Result<customization::PhoneCustomizationState, String> {
    let safe_vk = if hotkey_vk > 0 && hotkey_vk < 256 { hotkey_vk } else { 122 };
    let safe_mod = hotkey_mod & 0x7;
    update_companion_config_kv(|kv| {
        kv.insert("toggle_hotkey_vk".to_string(), safe_vk.to_string());
        kv.insert("toggle_hotkey_mod".to_string(), safe_mod.to_string());
        kv.insert("toggle_controller_bind".to_string(), controller_bind.trim().to_string());
        kv.insert("toggle_controller_label".to_string(), controller_label.trim().to_string());
    })?;
    companion_log(
        "INFO ",
        &format!(
            "Updated keybinds -> vk={} mod={} controller='{}'",
            safe_vk,
            safe_mod,
            controller_label.trim()
        ),
    );
    Ok(get_phone_customization())
}

#[tauri::command]
async fn capture_controller_button(
    timeout_ms: Option<u64>,
) -> Result<customization::CapturedControllerBind, String> {
    let ms = timeout_ms.unwrap_or(6000);
    tauri::async_runtime::spawn_blocking(move || customization::capture_controller_button_blocking(ms))
        .await
        .map_err(|_| "Gagal merekam tombol controller.".to_string())?
}

#[tauri::command]
fn launch_game(game_id: String, window: tauri::WebviewWindow) -> Result<String, String> {
    launch_client(game_id, None, None, None, window)
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    install_panic_crash_logger();

    let mut builder = tauri::Builder::default();

    #[cfg(desktop)]
    {
        builder = builder.plugin(tauri_plugin_single_instance::init(|app, _args, _cwd| {
            companion_log(
                "INFO ",
                "Second instance detected -> waking existing Nismara Companion window.",
            );
            open_or_restore_main_window(app);
        }));
    }

    builder
        .plugin(tauri_plugin_opener::init())
        .plugin(tauri_plugin_process::init())
        .plugin(tauri_plugin_updater::Builder::new().build())
        .setup(|app| {
            // Run primary-instance startup tasks ONLY after single-instance plugin confirms
            // this is the primary process (prevents duplicate instances from touching lockfiles/logs).
            cleanup_stale_up_directory();
            migrate_legacy_documents_storage();
            plugin_updater::sync_bundled_resources_if_newer();
            log_startup_diagnostics();

            let gatekeeper_guard = create_companion_gatekeeper();
            app.manage(gatekeeper_guard);

            // Radio IPC bridge (state/command JSON files for the in-game phone UI).
            radio::start_ipc_bridge();
            // Storing Unit IPC bridge & save-edit job dispatcher.
            storing::start_ipc_bridge();
            // Direct Client-to-R2 background route uploader (`data/pending_routes/`).
            route_upload::start_background_worker();

            // Background Offline Outbox Auto-Sync (60s interval, 0% CPU & 0 HTTP when pending_jobs/ is empty,
            // works seamlessly even in Ultra-Low-Power Tray Mode while skipping while ETS2/ATS is running)
            std::thread::spawn(|| {
                std::thread::sleep(Duration::from_secs(10));
                loop {
                    let data_dir = get_companion_data_dir();
                    if job_sync::count_pending_outbox_files(&data_dir) > 0 {
                        let game_running =
                            is_process_running("eurotrucks2") || is_process_running("amtrucks");
                        if !game_running {
                            let token = resolve_driver_token_with_migration();
                            if !token.is_empty() {
                                let report = job_sync::sync_pending_offline_jobs(
                                    &data_dir,
                                    &token,
                                    env!("CARGO_PKG_VERSION"),
                                    true,
                                    false,
                                );
                                if report.synced > 0 || report.quarantined > 0 {
                                    companion_log(
                                        "INFO ",
                                        &format!(
                                            "Background offline job sync: synced={}, failed={}, quarantined={}, remaining={}",
                                            report.synced, report.failed, report.quarantined, report.remaining
                                        ),
                                    );
                                }
                            }
                        }
                    }
                    std::thread::sleep(Duration::from_secs(60));
                }
            });

            let show_i = MenuItem::with_id(app, "show", "Buka Dashboard", true, None::<&str>)?;
            let portal_i = MenuItem::with_id(app, "portal", "Portal Web Driver", true, None::<&str>)?;
            let quit_i = MenuItem::with_id(app, "quit", "Keluar Aplikasi", true, None::<&str>)?;
            let tray_menu = Menu::with_items(app, &[&show_i, &portal_i, &quit_i])?;

            if let Some(icon) = app.default_window_icon().cloned() {
                let _tray = TrayIconBuilder::new()
                    .icon(icon)
                    .menu(&tray_menu)
                    .tooltip("Nismara Companion — Official VTC Hub")
                    .show_menu_on_left_click(false)
                    .on_menu_event(|app, event| {
                        match event.id().as_ref() {
                            "show" => {
                                open_or_restore_main_window(app);
                            }
                            "portal" => {
                                let _ = tauri_plugin_opener::open_url("https://transport.nismara.web.id", None::<&str>);
                            }
                            "quit" => {
                                ALLOW_APP_EXIT.store(true, Ordering::SeqCst);
                                set_windows_efficiency_mode(false);
                                app.exit(0);
                            }
                            _ => {}
                        }
                    })
                    .on_tray_icon_event(|tray, event| {
                        if let TrayIconEvent::Click {
                            button: MouseButton::Left,
                            button_state: MouseButtonState::Up,
                            ..
                        } = event {
                            let app = tray.app_handle();
                            if let Some(w) = app.get_webview_window("main") {
                                let is_active = w.is_visible().unwrap_or(false)
                                    && !w.is_minimized().unwrap_or(false);
                                if is_active {
                                    enter_tray_sleep_mode(&w);
                                } else {
                                    open_or_restore_main_window(app);
                                }
                            } else {
                                open_or_restore_main_window(app);
                            }
                        }
                    })
                    .build(app)?;
            }

            Ok(())
        })
        .on_window_event(|window, event| match event {
            tauri::WindowEvent::CloseRequested { .. } => {
                // Allow the WebView2 window to close & release all msedgewebview2.exe processes.
                // RunEvent::ExitRequested below prevents the Rust tray process & Gatekeeper from exiting.
                let _ = window.emit("companion-visibility", false);
                companion_log(
                    "INFO ",
                    "Window closed -> switching to Ultra-Low-Power Tray Mode (WebView2 unloaded).",
                );
            }
            tauri::WindowEvent::Destroyed => {
                if window.label() == "main" && !ALLOW_APP_EXIT.load(Ordering::SeqCst) {
                    set_windows_efficiency_mode(true);
                    // Trim working set again once WebView2 COM objects finish releasing
                    std::thread::spawn(|| {
                        std::thread::sleep(Duration::from_millis(450));
                        if EFFICIENCY_MODE_ACTIVE.load(Ordering::SeqCst) {
                            trim_process_working_set();
                        }
                    });
                }
            }
            tauri::WindowEvent::Resized(_) => {
                if window.label() == "main" {
                    let minimized = window.is_minimized().unwrap_or(false);
                    set_windows_efficiency_mode(minimized);
                }
            }
            _ => {}
        })
        .invoke_handler(tauri::generate_handler![
            get_system_status,
            install_plugin,
            auto_sync_plugins,
            check_plugin_update,
            apply_plugin_update,
            check_system_prereqs,
            install_vc_redist,
            launch_game,
            launch_client,
            get_plugin_config,
            save_plugin_config,
            start_discord_login,
            poll_discord_login,
            get_rpc_setting,
            set_rpc_setting,
            open_logs_folder,
            fetch_driver_profile,
            fetch_tracker_version,
            fetch_tracker_news,
            fetch_tracker_events,
            fetch_tracker_changelog,
            select_executable_file,
            select_directory,
            get_game_home_dirs,
            save_game_home_dirs,
            is_window_active,
            hide_to_tray,
            show_window,
            minimize_window,
            quit_app,
            prepare_for_update,
            get_pending_offline_jobs,
            sync_pending_offline_jobs,
            get_phone_customization,
            set_phone_wallpaper,
            import_wallpaper_dialog,
            download_wallpaper_url,
            delete_custom_wallpaper,
            list_game_screenshots,
            import_game_screenshot,
            save_keybind_settings,
            capture_controller_button,
            radio::get_radio_settings,
            radio::save_radio_settings,
            radio::list_audio_devices,
            radio::start_radio,
            radio::stop_radio,
            radio::set_radio_ptt,
            radio::set_radio_volume,
            hud_settings::get_hud_settings,
            hud_settings::save_hud_settings,
            hud_settings::reset_hud_settings
        ])
        .build(tauri::generate_context!())
        .expect("error while building Nismara Companion")
        .run(|_app_handle, event| {
            if let tauri::RunEvent::ExitRequested { api, .. } = event {
                if !ALLOW_APP_EXIT.load(Ordering::SeqCst) {
                    api.prevent_exit();
                }
            }
        });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn probe_game_directory_accepts_direct_exe_path() {
        let base = std::env::temp_dir().join(format!(
            "nismara_probe_exe_test_{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&base);
        let bin_dir = base.join("bin").join("win_x64");
        fs::create_dir_all(&bin_dir).expect("create bin_dir");
        let exe_path = bin_dir.join("amtrucks.exe");
        fs::write(&exe_path, b"stub").expect("write stub exe");

        let found = probe_game_directory(&exe_path, "American Truck Simulator", "amtrucks")
            .expect("should detect game from direct exe path");
        assert_eq!(found.0, base);
        assert_eq!(found.1, exe_path);
        assert_eq!(found.2, bin_dir.join("plugins"));
        assert_eq!(found.3, bin_dir.join("plugins").join("NismaraTracker.dll"));

        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn sha256_plugin_outdated_detects_same_size_different_content() {
        let base = std::env::temp_dir().join(format!(
            "nismara_hash_outdated_test_{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(&base).expect("create base");
        let src = base.join("src.dll");
        let installed = base.join("installed.dll");

        fs::write(&src, b"PLUGIN_V1012").expect("write src");
        fs::write(&installed, b"PLUGIN_V1011").expect("write installed");
        assert!(is_plugin_binary_outdated(&src, &installed));

        fs::write(&installed, b"PLUGIN_V1012").expect("write matching");
        assert!(!is_plugin_binary_outdated(&src, &installed));

        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn plugin_apply_result_serializes_sync_warnings() {
        let res = plugin_updater::PluginApplyResult {
            updated: true,
            version: "1.0.12-beta".to_string(),
            web_ui_updated: true,
            sync_reports: vec![],
            sync_warnings: vec!["American Truck Simulator: Gagal menyalin file tracker.".to_string()],
        };
        let json = serde_json::to_value(&res).expect("serialize");
        assert_eq!(json["sync_warnings"].as_array().unwrap().len(), 1);
    }
}
