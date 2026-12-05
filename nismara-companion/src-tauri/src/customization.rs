use serde::Serialize;
use std::collections::BTreeMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const MAX_WALLPAPER_BYTES: usize = 10 * 1024 * 1024; // 10 MB

#[derive(Serialize, Clone)]
pub struct CustomWallpaperEntry {
    pub filename: String,
    pub data_url: String,
}

#[derive(Serialize, Clone)]
pub struct PhoneCustomizationState {
    pub lockscreen_wallpaper: String,
    pub homescreen_wallpaper: String,
    pub phone_frame_color: i32,
    pub toggle_hotkey_vk: i32,
    pub toggle_hotkey_mod: i32,
    pub toggle_controller_bind: String,
    pub toggle_controller_label: String,
    pub custom_wallpapers: Vec<CustomWallpaperEntry>,
}

#[derive(Serialize, Clone)]
pub struct GameScreenshotItem {
    pub path: String,
    pub filename: String,
    pub game: String,
    pub preview_data_url: String,
}

#[derive(Serialize, Clone)]
pub struct CapturedControllerBind {
    pub bind: String,
    pub label: String,
}

fn base64_encode(input: &[u8]) -> String {
    const TABLE: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(((input.len() + 2) / 3) * 4);
    let mut i = 0;
    while i < input.len() {
        let b0 = input[i] as u32;
        let b1 = if i + 1 < input.len() { input[i + 1] as u32 } else { 0 };
        let b2 = if i + 2 < input.len() { input[i + 2] as u32 } else { 0 };
        let triple = (b0 << 16) | (b1 << 8) | b2;
        out.push(TABLE[((triple >> 18) & 0x3F) as usize] as char);
        out.push(TABLE[((triple >> 12) & 0x3F) as usize] as char);
        if i + 1 < input.len() {
            out.push(TABLE[((triple >> 6) & 0x3F) as usize] as char);
        } else {
            out.push('=');
        }
        if i + 2 < input.len() {
            out.push(TABLE[(triple & 0x3F) as usize] as char);
        } else {
            out.push('=');
        }
        i += 3;
    }
    out
}

pub fn detect_image_magic(bytes: &[u8]) -> Option<(&'static str, &'static str)> {
    if bytes.len() >= 8
        && bytes[0] == 0x89
        && bytes[1] == 0x50
        && bytes[2] == 0x4E
        && bytes[3] == 0x47
        && bytes[4] == 0x0D
        && bytes[5] == 0x0A
        && bytes[6] == 0x1A
        && bytes[7] == 0x0A
    {
        return Some((".png", "image/png"));
    }
    if bytes.len() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF {
        return Some((".jpg", "image/jpeg"));
    }
    if bytes.len() >= 12
        && &bytes[0..4] == b"RIFF"
        && &bytes[8..12] == b"WEBP"
    {
        return Some((".webp", "image/webp"));
    }
    None
}

pub fn is_safe_wallpaper_filename(name: &str) -> bool {
    if name.is_empty() || name.len() > 160 {
        return false;
    }
    if name.contains("..") || name.contains('/') || name.contains('\\') || name.contains(':') {
        return false;
    }
    let lower = name.to_ascii_lowercase();
    lower.ends_with(".png")
        || lower.ends_with(".jpg")
        || lower.ends_with(".jpeg")
        || lower.ends_with(".webp")
}

fn mime_for_filename(name: &str) -> &'static str {
    let lower = name.to_ascii_lowercase();
    if lower.ends_with(".png") {
        "image/png"
    } else if lower.ends_with(".webp") {
        "image/webp"
    } else {
        "image/jpeg"
    }
}

fn epoch_ms_now() -> u128 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis()
}

pub fn list_custom_wallpapers_with_previews(data_dir: &Path) -> Vec<CustomWallpaperEntry> {
    let walls_dir = data_dir.join("wallpapers");
    let _ = fs::create_dir_all(&walls_dir);

    let mut entries: Vec<(SystemTime, String, PathBuf)> = Vec::new();
    if let Ok(read_dir) = fs::read_dir(&walls_dir) {
        for entry in read_dir.flatten() {
            let path = entry.path();
            if !path.is_file() {
                continue;
            }
            let Some(name_os) = path.file_name() else { continue };
            let name = name_os.to_string_lossy().to_string();
            if !is_safe_wallpaper_filename(&name) {
                continue;
            }
            let mtime = entry
                .metadata()
                .and_then(|m| m.modified())
                .unwrap_or(UNIX_EPOCH);
            entries.push((mtime, name, path));
        }
    }

    entries.sort_by(|a, b| b.0.cmp(&a.0));
    entries.truncate(24);

    let mut result = Vec::with_capacity(entries.len());
    for (_, filename, path) in entries {
        if let Ok(bytes) = fs::read(&path) {
            if bytes.len() <= MAX_WALLPAPER_BYTES && !bytes.is_empty() {
                let mime = mime_for_filename(&filename);
                let data_url = format!("data:{};base64,{}", mime, base64_encode(&bytes));
                result.push(CustomWallpaperEntry { filename, data_url });
            }
        }
    }
    result
}

pub fn build_customization_state(
    data_dir: &Path,
    kv: &BTreeMap<String, String>,
) -> PhoneCustomizationState {
    PhoneCustomizationState {
        lockscreen_wallpaper: kv
            .get("lockscreen_wallpaper")
            .cloned()
            .filter(|s| !s.is_empty())
            .unwrap_or_else(|| "preset:ultramarine".to_string()),
        homescreen_wallpaper: kv
            .get("homescreen_wallpaper")
            .cloned()
            .filter(|s| !s.is_empty())
            .unwrap_or_else(|| "preset:midnight".to_string()),
        phone_frame_color: kv
            .get("phone_frame_color")
            .and_then(|v| v.parse::<i32>().ok())
            .unwrap_or(0)
            .clamp(0, 4),
        toggle_hotkey_vk: kv
            .get("toggle_hotkey_vk")
            .and_then(|v| v.parse::<i32>().ok())
            .filter(|&v| v > 0 && v < 256)
            .unwrap_or(122),
        toggle_hotkey_mod: kv
            .get("toggle_hotkey_mod")
            .and_then(|v| v.parse::<i32>().ok())
            .unwrap_or(0)
            & 0x7,
        toggle_controller_bind: kv
            .get("toggle_controller_bind")
            .cloned()
            .unwrap_or_default(),
        toggle_controller_label: kv
            .get("toggle_controller_label")
            .cloned()
            .unwrap_or_default(),
        custom_wallpapers: list_custom_wallpapers_with_previews(data_dir),
    }
}

pub fn import_wallpaper_bytes(data_dir: &Path, bytes: &[u8]) -> Result<String, String> {
    if bytes.is_empty() {
        return Err("File gambar kosong.".to_string());
    }
    if bytes.len() > MAX_WALLPAPER_BYTES {
        return Err("Ukuran gambar terlalu besar (maksimal 10 MB).".to_string());
    }
    let Some((ext, _)) = detect_image_magic(bytes) else {
        return Err("Format gambar harus PNG, JPG, atau WebP.".to_string());
    };
    let walls_dir = data_dir.join("wallpapers");
    fs::create_dir_all(&walls_dir)
        .map_err(|_| "Gagal menyiapkan folder penyimpanan wallpaper.".to_string())?;
    let filename = format!("wp_{}{}", epoch_ms_now(), ext);
    let dest = walls_dir.join(&filename);
    fs::write(&dest, bytes)
        .map_err(|_| "Gagal menyimpan wallpaper ke penyimpanan lokal.".to_string())?;
    Ok(filename)
}

pub fn import_wallpaper_from_file(data_dir: &Path, src_path: &Path) -> Result<String, String> {
    let meta = fs::metadata(src_path).map_err(|_| "File gambar tidak ditemukan.".to_string())?;
    if meta.len() as usize > MAX_WALLPAPER_BYTES {
        return Err("Ukuran gambar terlalu besar (maksimal 10 MB).".to_string());
    }
    let bytes = fs::read(src_path).map_err(|_| "Gagal membaca file gambar.".to_string())?;
    import_wallpaper_bytes(data_dir, &bytes)
}

pub fn list_recent_game_screenshots(
    ets2_home: &Path,
    ats_home: &Path,
) -> Vec<GameScreenshotItem> {
    let mut found: Vec<(SystemTime, String, PathBuf)> = Vec::new();
    let sources = [
        ("ETS2", ets2_home.join("screenshot")),
        ("ATS", ats_home.join("screenshot")),
    ];

    for (game_tag, dir) in sources {
        if let Ok(rd) = fs::read_dir(&dir) {
            for entry in rd.flatten() {
                let path = entry.path();
                if !path.is_file() {
                    continue;
                }
                let Some(name_os) = path.file_name() else { continue };
                let name = name_os.to_string_lossy().to_string();
                let lower = name.to_ascii_lowercase();
                if !(lower.ends_with(".png") || lower.ends_with(".jpg") || lower.ends_with(".jpeg")) {
                    continue;
                }
                let meta = match entry.metadata() {
                    Ok(m) => m,
                    Err(_) => continue,
                };
                if meta.len() as usize > MAX_WALLPAPER_BYTES {
                    continue;
                }
                let mtime = meta.modified().unwrap_or(UNIX_EPOCH);
                found.push((mtime, game_tag.to_string(), path));
            }
        }
    }

    found.sort_by(|a, b| b.0.cmp(&a.0));
    found.truncate(12);

    let mut out = Vec::with_capacity(found.len());
    for (_, game, path) in found {
        let filename = path
            .file_name()
            .map(|n| n.to_string_lossy().to_string())
            .unwrap_or_default();
        let preview_data_url = match fs::read(&path) {
            Ok(bytes) if !bytes.is_empty() && bytes.len() <= 6 * 1024 * 1024 => {
                format!("data:{};base64,{}", mime_for_filename(&filename), base64_encode(&bytes))
            }
            _ => String::new(),
        };
        out.push(GameScreenshotItem {
            path: path.to_string_lossy().to_string(),
            filename,
            game,
            preview_data_url,
        });
    }
    out
}

pub fn download_wallpaper_from_https_url(data_dir: &Path, raw_url: &str) -> Result<String, String> {
    let url = raw_url.trim();
    if !url.starts_with("https://") {
        return Err("Gunakan tautan gambar yang diawali https://".to_string());
    }
    let after_scheme = &url["https://".len()..];
    let host_port = after_scheme.split('/').next().unwrap_or("");
    let host = host_port.split(':').next().unwrap_or("").to_ascii_lowercase();
    if host.is_empty()
        || host == "localhost"
        || host == "::1"
        || host == "[::1]"
        || host.starts_with("127.")
        || host.starts_with("10.")
        || host.starts_with("192.168.")
        || host.starts_with("169.254.")
    {
        return Err("Alamat gambar lokal tidak diizinkan.".to_string());
    }

    #[cfg(target_os = "windows")]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        let output = std::process::Command::new("curl.exe")
            .args([
                "-fsSL",
                "--proto",
                "=https",
                "--max-time",
                "15",
                "--max-filesize",
                "10485760",
                url,
            ])
            .creation_flags(CREATE_NO_WINDOW)
            .output()
            .map_err(|_| "Gagal memulai unduhan gambar.".to_string())?;
        if !output.status.success() {
            return Err("Gagal mengunduh gambar. Periksa tautan atau koneksi Anda.".to_string());
        }
        return import_wallpaper_bytes(data_dir, &output.stdout);
    }

    #[cfg(not(target_os = "windows"))]
    {
        let output = std::process::Command::new("curl")
            .args([
                "-fsSL",
                "--proto",
                "=https",
                "--max-time",
                "15",
                "--max-filesize",
                "10485760",
                url,
            ])
            .output()
            .map_err(|_| "Gagal memulai unduhan gambar.".to_string())?;
        if !output.status.success() {
            return Err("Gagal mengunduh gambar. Periksa tautan atau koneksi Anda.".to_string());
        }
        import_wallpaper_bytes(data_dir, &output.stdout)
    }
}

// ============================================================================
// Passive Read-Only Gamepad & Steering Wheel Button Capture (Windows)
// Uses winmm joyGetPosEx/joyGetDevCapsW + dynamic XInputGetState (Zero DirectInput8)
// ============================================================================

#[cfg(target_os = "windows")]
pub fn capture_controller_button_blocking(timeout_ms: u64) -> Result<CapturedControllerBind, String> {
    use std::ffi::c_void;

    #[repr(C)]
    struct JoyInfoEx {
        dw_size: u32,
        dw_flags: u32,
        dw_xpos: u32,
        dw_ypos: u32,
        dw_zpos: u32,
        dw_rpos: u32,
        dw_upos: u32,
        dw_vpos: u32,
        dw_buttons: u32,
        dw_button_number: u32,
        dw_pov: u32,
        dw_reserved1: u32,
        dw_reserved2: u32,
    }

    #[repr(C)]
    struct JoyCapsW {
        w_mid: u16,
        w_pid: u16,
        sz_pname: [u16; 32],
        w_xmin: u32,
        w_xmax: u32,
        w_ymin: u32,
        w_ymax: u32,
        w_zmin: u32,
        w_zmax: u32,
        w_num_buttons: u32,
        w_period_min: u32,
        w_period_max: u32,
        w_rmin: u32,
        w_rmax: u32,
        w_umin: u32,
        w_umax: u32,
        w_vmin: u32,
        w_vmax: u32,
        w_caps: u32,
        w_max_axes: u32,
        w_num_axes: u32,
        w_max_buttons: u32,
        sz_reg_key: [u16; 32],
        sz_oem_vxd: [u16; 260],
    }

    #[repr(C, packed)]
    #[derive(Clone, Copy, Default)]
    struct XInputGamepad {
        w_buttons: u16,
        b_left_trigger: u8,
        b_right_trigger: u8,
        s_thumb_lx: i16,
        s_thumb_ly: i16,
        s_thumb_rx: i16,
        s_thumb_ry: i16,
    }

    #[repr(C, packed)]
    #[derive(Clone, Copy, Default)]
    struct XInputState {
        dw_packet_number: u32,
        gamepad: XInputGamepad,
    }

    type XInputGetStateFn = unsafe extern "system" fn(u32, *mut XInputState) -> u32;

    #[link(name = "winmm")]
    unsafe extern "system" {
        fn joyGetNumDevs() -> u32;
        fn joyGetPosEx(u_joy_id: u32, pji: *mut JoyInfoEx) -> u32;
        fn joyGetDevCapsW(u_joy_id: usize, pjc: *mut JoyCapsW, cbjc: u32) -> u32;
    }

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn LoadLibraryA(lp_lib_file_name: *const u8) -> *mut c_void;
        fn GetProcAddress(h_module: *mut c_void, lp_proc_name: *const u8) -> *mut c_void;
    }

    fn resolve_xinput() -> Option<XInputGetStateFn> {
        let dlls: [&[u8]; 3] = [b"xinput1_4.dll\0", b"xinput9_1_0.dll\0", b"xinput1_3.dll\0"];
        for dll in dlls {
            unsafe {
                let h = LoadLibraryA(dll.as_ptr());
                if !h.is_null() {
                    let sym = GetProcAddress(h, b"XInputGetState\0".as_ptr());
                    if !sym.is_null() {
                        return Some(std::mem::transmute::<*mut c_void, XInputGetStateFn>(sym));
                    }
                }
            }
        }
        None
    }

    fn poll_xinput(fn_ptr: Option<XInputGetStateFn>) -> [u16; 4] {
        let mut out = [0u16; 4];
        let Some(f) = fn_ptr else { return out };
        for i in 0..4u32 {
            let mut st = XInputState::default();
            let rc = unsafe { f(i, &mut st) };
            if rc == 0 {
                out[i as usize] = st.gamepad.w_buttons;
            }
        }
        out
    }

    #[derive(Clone, Default)]
    struct JoySnap {
        connected: bool,
        vid: u16,
        pid: u16,
        buttons: u32,
        name: String,
    }

    fn poll_joys() -> [JoySnap; 16] {
        const JOY_RETURNBUTTONS: u32 = 0x0000_0080;
        let mut out: [JoySnap; 16] = std::array::from_fn(|_| JoySnap::default());
        let max_devs = unsafe { joyGetNumDevs() }.min(16);
        for i in 0..max_devs {
            let mut ji = JoyInfoEx {
                dw_size: std::mem::size_of::<JoyInfoEx>() as u32,
                dw_flags: JOY_RETURNBUTTONS,
                dw_xpos: 0,
                dw_ypos: 0,
                dw_zpos: 0,
                dw_rpos: 0,
                dw_upos: 0,
                dw_vpos: 0,
                dw_buttons: 0,
                dw_button_number: 0,
                dw_pov: 0,
                dw_reserved1: 0,
                dw_reserved2: 0,
            };
            if unsafe { joyGetPosEx(i, &mut ji) } != 0 {
                continue;
            }
            let mut caps: JoyCapsW = unsafe { std::mem::zeroed() };
            if unsafe {
                joyGetDevCapsW(i as usize, &mut caps, std::mem::size_of::<JoyCapsW>() as u32)
            } != 0
            {
                continue;
            }
            let end = caps
                .sz_pname
                .iter()
                .position(|&c| c == 0)
                .unwrap_or(caps.sz_pname.len());
            let name = String::from_utf16_lossy(&caps.sz_pname[..end])
                .trim()
                .to_string();
            out[i as usize] = JoySnap {
                connected: true,
                vid: caps.w_mid,
                pid: caps.w_pid,
                buttons: ji.dw_buttons,
                name,
            };
        }
        out
    }

    fn xinput_label(mask: u16) -> &'static str {
        match mask {
            0x0001 => "Gamepad • D-Pad Atas",
            0x0002 => "Gamepad • D-Pad Bawah",
            0x0004 => "Gamepad • D-Pad Kiri",
            0x0008 => "Gamepad • D-Pad Kanan",
            0x0010 => "Gamepad • Start / Menu",
            0x0020 => "Gamepad • Back / View",
            0x0040 => "Gamepad • L3",
            0x0080 => "Gamepad • R3",
            0x0100 => "Gamepad • LB",
            0x0200 => "Gamepad • RB",
            0x1000 => "Gamepad • A",
            0x2000 => "Gamepad • B",
            0x4000 => "Gamepad • X",
            0x8000 => "Gamepad • Y",
            _ => "Gamepad • Tombol",
        }
    }

    fn friendly_device_name(vid: u16, pid: u16, raw: &str) -> String {
        match (vid, pid) {
            (0x046D, 0xC24F) => "Logitech G29".to_string(),
            (0x046D, 0xC262) => "Logitech G920".to_string(),
            (0x046D, 0xC266 | 0xC267 | 0xC26E) => "Logitech G923".to_string(),
            (0x046D, 0xC29B) => "Logitech G27".to_string(),
            (0x046D, 0xC299) => "Logitech G25".to_string(),
            (0x046D, 0xC29A) => "Logitech DFGT".to_string(),
            (0x046D, _) => "Logitech Wheel".to_string(),
            (0x044F, _) => "Thrustmaster".to_string(),
            (0x346E, _) => "MOZA Racing".to_string(),
            (0x0EB7, _) => "Fanatec".to_string(),
            (0x054C, _) => "PlayStation Controller".to_string(),
            (0x045E, _) => "Xbox Controller".to_string(),
            _ => {
                if !raw.is_empty() && raw != "Microsoft PC-joystick driver" {
                    raw.to_string()
                } else {
                    "Controller".to_string()
                }
            }
        }
    }

    let xfn = resolve_xinput();
    let base_x = poll_xinput(xfn);
    let base_j = poll_joys();

    let deadline = Instant::now() + Duration::from_millis(timeout_ms.clamp(2000, 10000));
    while Instant::now() < deadline {
        std::thread::sleep(Duration::from_millis(30));

        let cur_x = poll_xinput(xfn);
        for i in 0..4 {
            let newly = cur_x[i] & !base_x[i];
            if newly != 0 {
                let single = newly & newly.wrapping_neg();
                return Ok(CapturedControllerBind {
                    bind: format!("xinput:{:04X}", single),
                    label: xinput_label(single).to_string(),
                });
            }
        }

        let cur_j = poll_joys();
        for i in 0..16 {
            if !cur_j[i].connected {
                continue;
            }
            let prev_btns = if base_j[i].connected { base_j[i].buttons } else { 0 };
            let newly = cur_j[i].buttons & !prev_btns;
            if newly != 0 {
                for b in 0..32u32 {
                    if (newly & (1u32 << b)) != 0 {
                        let btn_num = b + 1;
                        let dev = friendly_device_name(cur_j[i].vid, cur_j[i].pid, &cur_j[i].name);
                        return Ok(CapturedControllerBind {
                            bind: format!(
                                "joy:{:04X}:{:04X}:btn:{}",
                                cur_j[i].vid, cur_j[i].pid, btn_num
                            ),
                            label: format!("{} • Tombol {}", dev, btn_num),
                        });
                    }
                }
            }
        }
    }

    Err("Waktu perekaman habis. Tekan salah satu tombol di gamepad atau setir lalu coba lagi.".to_string())
}

#[cfg(not(target_os = "windows"))]
pub fn capture_controller_button_blocking(_timeout_ms: u64) -> Result<CapturedControllerBind, String> {
    Err("Perekaman tombol controller langsung tersedia di Windows.".to_string())
}
