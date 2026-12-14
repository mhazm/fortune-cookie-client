//! Independent In-Game Tracker Plugin & Phone UI Hot-Updater.
//!
//! Decouples `NismaraTracker.dll` + `web-ui/` updates from full Nismara Companion desktop
//! installer releases. Fetches `https://releases.nismara.web.id/plugin/latest.json`, verifies
//! both SHA-256 and Ed25519 minisign signatures (matching `tauri.conf.json` pubkey), and
//! directly replaces the writable `resources/` directory only after explicit user confirmation.

use std::fs;
use std::io::Cursor;
use std::path::{Component, Path, PathBuf};

use flate2::read::GzDecoder;
use semver::Version;
use serde::{Deserialize, Serialize};
use tar::Archive;

use crate::security;

const PLUGIN_MANIFEST_URL: &str = "https://releases.nismara.web.id/plugin/latest.json";
const MAX_DOWNLOAD_BYTES: usize = 25 * 1024 * 1024; // 25 MB safety cap
const PLUGIN_VERSION_FILENAME: &str = "plugin_version.txt";

/// Exact Ed25519 minisign public key matching `nismara-companion/src-tauri/tauri.conf.json`.
const MINISIGN_PUBKEY_TEXT: &str = "untrusted comment: minisign public key: C52A74D3ACA8256C\nRWRsJais03QqxSrhFQhRkdQvPStr2FZp3KwAHrt1PNFlY8i76HK+JZYO\n";

#[derive(Debug, Clone, Deserialize, Serialize)]
pub struct PluginAssetDescriptor {
    pub url: String,
    pub sha256: String,
    pub signature: String,
    #[serde(default)]
    pub size: u64,
}

#[derive(Debug, Clone, Deserialize, Serialize)]
pub struct RemotePluginManifest {
    pub version: String,
    #[serde(default)]
    pub min_companion_version: Option<String>,
    #[serde(default)]
    pub pub_date: String,
    #[serde(default)]
    pub notes: String,
    pub dll: PluginAssetDescriptor,
    #[serde(default)]
    pub web_ui: Option<PluginAssetDescriptor>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PluginUpdateCheck {
    pub available: bool,
    pub current_version: String,
    pub latest_version: String,
    pub notes: String,
    pub pub_date: String,
    pub requires_companion_update: bool,
    pub min_companion_version: Option<String>,
    pub download_size_bytes: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PluginApplyResult {
    pub updated: bool,
    pub version: String,
    pub web_ui_updated: bool,
    pub sync_reports: Vec<String>,
}

pub fn get_writable_resources_dir() -> PathBuf {
    let dir = crate::get_companion_root_dir().join("resources");
    let _ = fs::create_dir_all(&dir);
    dir
}

/// Finds the read-only/installer-bundled `resources/` directory next to the Companion binary,
/// if it is distinct from `get_writable_resources_dir()`.
pub fn find_installer_bundled_resources_dir() -> Option<PathBuf> {
    if let Ok(exe_path) = std::env::current_exe() {
        if let Some(parent) = exe_path.parent() {
            let candidates = [
                parent.join("resources"),
                parent.join("_up_").join("resources"),
                parent.join("..").join("resources"),
                parent.join("..").join("src-tauri").join("resources"),
            ];
            for cand in candidates {
                if cand.join("NismaraTracker.dll").exists() {
                    return Some(cand);
                }
            }
        }
    }
    None
}

fn read_version_file(dir: &Path) -> Option<String> {
    let raw = fs::read_to_string(dir.join(PLUGIN_VERSION_FILENAME)).ok()?;
    let trimmed = raw.trim().trim_start_matches('v').trim();
    if trimmed.is_empty() {
        None
    } else {
        Some(trimmed.to_string())
    }
}

pub fn get_bundled_plugin_version() -> String {
    if let Some(bundled_dir) = find_installer_bundled_resources_dir() {
        if let Some(v) = read_version_file(&bundled_dir) {
            return v;
        }
    }
    env!("CARGO_PKG_VERSION").to_string()
}

pub fn get_active_plugin_version() -> String {
    let writable_dir = get_writable_resources_dir();
    if let Some(v) = read_version_file(&writable_dir) {
        return v;
    }
    get_bundled_plugin_version()
}

pub fn parse_semver(raw: &str) -> Option<Version> {
    let cleaned = raw.trim().trim_start_matches(['v', 'V']);
    Version::parse(cleaned).ok()
}

pub fn is_version_newer(candidate: &str, current: &str) -> bool {
    match (parse_semver(candidate), parse_semver(current)) {
        (Some(cand), Some(cur)) => cand > cur,
        _ => candidate.trim() != current.trim() && !candidate.trim().is_empty(),
    }
}

pub fn is_version_at_least(current: &str, required: &str) -> bool {
    match (parse_semver(current), parse_semver(required)) {
        (Some(cur), Some(req)) => cur >= req,
        _ => true,
    }
}

/// Returns `true` when the installer-bundled plugin version should replace the writable
/// resources directory (i.e. missing local plugin or freshly upgraded Companion installer).
pub fn should_overwrite_writable_from_bundled(
    bundled_version: &str,
    writable_version: Option<&str>,
    writable_dll_exists: bool,
) -> bool {
    if !writable_dll_exists {
        return true;
    }
    match writable_version {
        None => true,
        Some(local_ver) => is_version_newer(bundled_version, local_ver),
    }
}

/// On Linux (AppImage / `.deb` in `/usr/lib`) or Windows MSI (`Program Files`), where the
/// executable's bundled `resources/` directory is separate from `get_writable_resources_dir()`,
/// copy bundled files into writable `resources/` whenever the installer has a newer version
/// or local files are missing. On Windows NSIS both directories are identical so this is a no-op.
pub fn sync_bundled_resources_if_newer() {
    let writable_dir = get_writable_resources_dir();
    let Some(bundled_dir) = find_installer_bundled_resources_dir() else {
        return;
    };

    // If installer resources and writable resources point to the same directory (Windows NSIS),
    // the NSIS installer already replaced everything directly.
    if paths_refer_to_same_dir(&bundled_dir, &writable_dir) {
        return;
    }

    let bundled_ver = read_version_file(&bundled_dir)
        .unwrap_or_else(|| env!("CARGO_PKG_VERSION").to_string());
    let local_ver = read_version_file(&writable_dir);
    let local_dll_exists = writable_dir.join("NismaraTracker.dll").exists();

    if !should_overwrite_writable_from_bundled(&bundled_ver, local_ver.as_deref(), local_dll_exists) {
        return;
    }

    let src_dll = bundled_dir.join("NismaraTracker.dll");
    let dst_dll = writable_dir.join("NismaraTracker.dll");
    if src_dll.exists() {
        let _ = fs::copy(&src_dll, &dst_dll);
    }

    let src_webui = bundled_dir.join("web-ui");
    let dst_webui = writable_dir.join("web-ui");
    if src_webui.exists() {
        crate::copy_dir_recursive(&src_webui, &dst_webui);
    }

    let _ = fs::write(
        writable_dir.join(PLUGIN_VERSION_FILENAME),
        format!("{}\n", bundled_ver),
    );
    crate::companion_log(
        "INFO ",
        &format!(
            "[PLUGIN UPDATER] Synced bundled plugin v{} into writable resources ({:?}).",
            bundled_ver, writable_dir
        ),
    );
}

fn paths_refer_to_same_dir(a: &Path, b: &Path) -> bool {
    if a == b {
        return true;
    }
    match (fs::canonicalize(a), fs::canonicalize(b)) {
        (Ok(ca), Ok(cb)) => ca == cb,
        _ => false,
    }
}

fn is_allowed_release_url(url: &str) -> bool {
    let trimmed = url.trim();
    trimmed.starts_with("https://releases.nismara.web.id/")
}

fn decode_base64_standard(input: &str) -> Result<Vec<u8>, String> {
    let mut out = Vec::with_capacity((input.len() * 3) / 4);
    let mut buf: u32 = 0;
    let mut bits: u32 = 0;

    for b in input.bytes() {
        if b.is_ascii_whitespace() {
            continue;
        }
        if b == b'=' {
            break;
        }
        let val = match b {
            b'A'..=b'Z' => (b - b'A') as u32,
            b'a'..=b'z' => (b - b'a' + 26) as u32,
            b'0'..=b'9' => (b - b'0' + 52) as u32,
            b'+' => 62,
            b'/' => 63,
            _ => return Err("Karakter tanda tangan tidak valid.".to_string()),
        };
        buf = (buf << 6) | val;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push(((buf >> bits) & 0xFF) as u8);
        }
    }

    Ok(out)
}

fn decode_minisign_signature_text(sig_raw: &str) -> Result<String, String> {
    let trimmed = sig_raw.trim();
    if trimmed.is_empty() {
        return Err("Tanda tangan pembaruan kosong.".to_string());
    }
    if trimmed.starts_with("untrusted comment:") {
        return Ok(trimmed.to_string());
    }
    let decoded = decode_base64_standard(trimmed)?;
    String::from_utf8(decoded).map_err(|_| "Format tanda tangan tidak valid.".to_string())
}

pub fn verify_bytes_integrity(
    bytes: &[u8],
    expected_sha256: &str,
    minisign_sig_b64: &str,
) -> Result<(), String> {
    verify_bytes_integrity_with_pubkey(bytes, expected_sha256, minisign_sig_b64, MINISIGN_PUBKEY_TEXT)
}

pub fn verify_bytes_integrity_with_pubkey(
    bytes: &[u8],
    expected_sha256: &str,
    minisign_sig_b64: &str,
    pubkey_text: &str,
) -> Result<(), String> {
    let actual_sha256 = security::sha256_bytes_hex_upper(bytes);
    let expected_norm = expected_sha256.trim().to_uppercase();
    if expected_norm.len() != 64 || actual_sha256 != expected_norm {
        return Err("Verifikasi keutuhan berkas pembaruan gagal. Silakan coba lagi.".to_string());
    }

    let pubkey = minisign_verify::PublicKey::decode(pubkey_text)
        .map_err(|_| "Kunci verifikasi internal tidak valid.".to_string())?;
    let sig_text = decode_minisign_signature_text(minisign_sig_b64)?;
    let signature = minisign_verify::Signature::decode(&sig_text)
        .map_err(|_| "Tanda tangan berkas pembaruan tidak valid.".to_string())?;

    pubkey
        .verify(bytes, &signature, false)
        .map_err(|_| "Tanda tangan keamanan pembaruan tidak cocok.".to_string())?;

    Ok(())
}

fn https_download_bytes(url: &str, timeout_secs: u32, max_bytes: usize) -> Result<Vec<u8>, String> {
    if !is_allowed_release_url(url) {
        return Err("Alamat unduhan pembaruan tidak dikenali.".to_string());
    }

    let timeout_str = timeout_secs.to_string();
    let max_size_str = max_bytes.to_string();

    #[cfg(target_os = "windows")]
    let output = {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        std::process::Command::new("curl.exe")
            .args([
                "-fsSL",
                "--proto",
                "=https",
                "--max-time",
                &timeout_str,
                "--max-filesize",
                &max_size_str,
                "-H",
                "Cache-Control: no-cache",
                url,
            ])
            .creation_flags(CREATE_NO_WINDOW)
            .output()
            .map_err(|_| "Gagal menghubungi server pembaruan.".to_string())?
    };

    #[cfg(not(target_os = "windows"))]
    let output = {
        std::process::Command::new("curl")
            .args([
                "-fsSL",
                "--proto",
                "=https",
                "--max-time",
                &timeout_str,
                "--max-filesize",
                &max_size_str,
                "-H",
                "Cache-Control: no-cache",
                url,
            ])
            .output()
            .map_err(|_| "Gagal menghubungi server pembaruan.".to_string())?
    };

    if !output.status.success() {
        return Err("Gagal mengunduh data pembaruan. Periksa koneksi internet Anda.".to_string());
    }
    if output.stdout.is_empty() || output.stdout.len() > max_bytes {
        return Err("Ukuran berkas pembaruan tidak valid.".to_string());
    }
    Ok(output.stdout)
}

pub fn fetch_remote_manifest() -> Result<RemotePluginManifest, String> {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let url = format!("{}?t={}", PLUGIN_MANIFEST_URL, ts);
    let bytes = https_download_bytes(&url, 15, 256 * 1024)?;
    serde_json::from_slice::<RemotePluginManifest>(&bytes)
        .map_err(|_| "Data pembaruan pelacak belum tersedia.".to_string())
}

pub fn evaluate_manifest(
    manifest: &RemotePluginManifest,
    current_plugin_version: &str,
    current_companion_version: &str,
) -> PluginUpdateCheck {
    let latest_version = manifest.version.trim().trim_start_matches(['v', 'V']).to_string();
    let current_version = current_plugin_version
        .trim()
        .trim_start_matches(['v', 'V'])
        .to_string();

    let min_comp = manifest
        .min_companion_version
        .as_deref()
        .map(|s| s.trim().trim_start_matches(['v', 'V']).to_string())
        .filter(|s| !s.is_empty());

    let requires_companion_update = min_comp
        .as_deref()
        .map(|req| !is_version_at_least(current_companion_version, req))
        .unwrap_or(false);

    let newer = is_version_newer(&latest_version, &current_version);
    let total_size = manifest.dll.size
        + manifest.web_ui.as_ref().map(|w| w.size).unwrap_or(0);

    PluginUpdateCheck {
        available: newer && !requires_companion_update,
        current_version,
        latest_version,
        notes: manifest.notes.trim().to_string(),
        pub_date: manifest.pub_date.trim().to_string(),
        requires_companion_update: newer && requires_companion_update,
        min_companion_version: min_comp,
        download_size_bytes: total_size,
    }
}

pub fn check_plugin_update_blocking() -> Result<PluginUpdateCheck, String> {
    let manifest = fetch_remote_manifest()?;
    let current_plugin = get_active_plugin_version();
    let current_companion = env!("CARGO_PKG_VERSION");
    Ok(evaluate_manifest(&manifest, &current_plugin, current_companion))
}

/// Safely extracts a `.tar.gz` archive into a staging folder (rejecting path traversal,
/// absolute paths, and symlinks) and atomically swaps it into `target_webui_dir`.
pub fn safe_extract_tar_gz_replace(archive_bytes: &[u8], target_webui_dir: &Path) -> Result<(), String> {
    let parent = target_webui_dir
        .parent()
        .ok_or_else(|| "Folder tujuan tampilan tidak valid.".to_string())?;
    fs::create_dir_all(parent).map_err(|_| "Gagal menyiapkan folder tujuan pembaruan.".to_string())?;

    let tmp_dir = parent.join("web-ui.tmp");
    let bak_dir = parent.join("web-ui.bak");

    let _ = fs::remove_dir_all(&tmp_dir);
    fs::create_dir_all(&tmp_dir)
        .map_err(|_| "Gagal membuat folder sementara pembaruan.".to_string())?;

    let decoder = GzDecoder::new(Cursor::new(archive_bytes));
    let mut archive = Archive::new(decoder);

    let entries = archive
        .entries()
        .map_err(|_| "Arsip tampilan tidak dapat dibaca.".to_string())?;

    for entry_res in entries {
        let mut entry = entry_res.map_err(|_| "Isi arsip tampilan rusak.".to_string())?;
        let entry_type = entry.header().entry_type();
        if entry_type.is_symlink() || entry_type.is_hard_link() {
            let _ = fs::remove_dir_all(&tmp_dir);
            return Err("Arsip tampilan mengandung tautan tidak diizinkan.".to_string());
        }

        let rel_path = entry
            .path()
            .map_err(|_| "Jalur berkas dalam arsip tidak valid.".to_string())?
            .into_owned();

        let mut clean_rel = PathBuf::new();
        for comp in rel_path.components() {
            match comp {
                Component::Normal(part) => clean_rel.push(part),
                Component::CurDir => {}
                Component::ParentDir | Component::RootDir | Component::Prefix(_) => {
                    let _ = fs::remove_dir_all(&tmp_dir);
                    return Err("Arsip tampilan mengandung jalur berkas tidak aman.".to_string());
                }
            }
        }

        if clean_rel.as_os_str().is_empty() {
            continue;
        }

        let out_path = tmp_dir.join(&clean_rel);
        if entry_type.is_dir() {
            fs::create_dir_all(&out_path)
                .map_err(|_| "Gagal membuat subfolder tampilan.".to_string())?;
        } else if entry_type.is_file() {
            if let Some(p) = out_path.parent() {
                fs::create_dir_all(p)
                    .map_err(|_| "Gagal menyiapkan subfolder tampilan.".to_string())?;
            }
            let mut out_file = fs::File::create(&out_path)
                .map_err(|_| "Gagal menulis berkas tampilan baru.".to_string())?;
            std::io::copy(&mut entry, &mut out_file)
                .map_err(|_| "Gagal mengekstrak berkas tampilan baru.".to_string())?;
        }
    }

    if !tmp_dir.join("index.html").exists() {
        let _ = fs::remove_dir_all(&tmp_dir);
        return Err("Paket tampilan tidak lengkap.".to_string());
    }

    let _ = fs::remove_dir_all(&bak_dir);
    let had_existing = target_webui_dir.exists();
    if had_existing {
        fs::rename(target_webui_dir, &bak_dir)
            .map_err(|_| {
                let _ = fs::remove_dir_all(&tmp_dir);
                "Gagal mengganti folder tampilan lama. Pastikan game sudah ditutup.".to_string()
            })?;
    }

    if let Err(_) = fs::rename(&tmp_dir, target_webui_dir) {
        if had_existing && bak_dir.exists() {
            let _ = fs::rename(&bak_dir, target_webui_dir);
        }
        let _ = fs::remove_dir_all(&tmp_dir);
        return Err("Gagal menerapkan tampilan baru.".to_string());
    }

    let _ = fs::remove_dir_all(&bak_dir);
    Ok(())
}

fn replace_file_atomic(target: &Path, bytes: &[u8]) -> Result<(), String> {
    if let Some(parent) = target.parent() {
        fs::create_dir_all(parent)
            .map_err(|_| "Gagal menyiapkan folder tujuan pembaruan.".to_string())?;
    }

    let tmp_path = target.with_extension("tmp");
    fs::write(&tmp_path, bytes)
        .map_err(|_| "Gagal menyimpan berkas pembaruan sementara.".to_string())?;

    if target.exists() {
        let bak_path = target.with_extension("bak");
        let _ = fs::remove_file(&bak_path);
        fs::rename(target, &bak_path).map_err(|_| {
            let _ = fs::remove_file(&tmp_path);
            "Berkas pelacak sedang digunakan. Tutup game terlebih dahulu lalu coba lagi.".to_string()
        })?;
        if fs::rename(&tmp_path, target).is_err() {
            let _ = fs::rename(&bak_path, target);
            let _ = fs::remove_file(&tmp_path);
            return Err("Gagal mengganti berkas pelacak terbaru.".to_string());
        }
        let _ = fs::remove_file(&bak_path);
    } else {
        fs::rename(&tmp_path, target).map_err(|_| {
            let _ = fs::remove_file(&tmp_path);
            "Gagal memindahkan berkas pelacak terbaru.".to_string()
        })?;
    }

    Ok(())
}

pub fn apply_plugin_update_blocking() -> Result<(String, bool), String> {
    // 1. Refuse cleanly if ETS2 or ATS is running so game plugin DLL is never half-replaced
    if crate::is_process_running("eurotrucks2") || crate::is_process_running("amtrucks") {
        return Err(
            "Tutup game ETS2 atau ATS terlebih dahulu sebelum memasang pembaruan pelacak."
                .to_string(),
        );
    }

    // 2. Fetch and re-validate manifest
    let manifest = fetch_remote_manifest()?;
    let current_companion = env!("CARGO_PKG_VERSION");
    let check = evaluate_manifest(&manifest, &get_active_plugin_version(), current_companion);

    if check.requires_companion_update {
        return Err(
            "Pembaruan pelacak ini memerlukan versi Nismara Companion yang lebih baru. Perbarui aplikasi terlebih dahulu."
                .to_string(),
        );
    }

    // 3. Download and cryptographically verify NismaraTracker.dll
    let dll_bytes = https_download_bytes(&manifest.dll.url, 45, MAX_DOWNLOAD_BYTES)?;
    verify_bytes_integrity(&dll_bytes, &manifest.dll.sha256, &manifest.dll.signature)?;

    // 4. Download and cryptographically verify web-ui.tar.gz (if included in manifest)
    let web_ui_bytes = if let Some(ref web_ui) = manifest.web_ui {
        let bytes = https_download_bytes(&web_ui.url, 45, MAX_DOWNLOAD_BYTES)?;
        verify_bytes_integrity(&bytes, &web_ui.sha256, &web_ui.signature)?;
        Some(bytes)
    } else {
        None
    };

    // 5. Direct replace into writable resources/ directory
    let resources_dir = get_writable_resources_dir();
    replace_file_atomic(&resources_dir.join("NismaraTracker.dll"), &dll_bytes)?;

    let mut web_ui_updated = false;
    if let Some(bytes) = web_ui_bytes {
        safe_extract_tar_gz_replace(&bytes, &resources_dir.join("web-ui"))?;
        web_ui_updated = true;
    }

    let clean_ver = check.latest_version.clone();
    fs::write(
        resources_dir.join(PLUGIN_VERSION_FILENAME),
        format!("{}\n", clean_ver),
    )
    .map_err(|_| "Gagal menyimpan informasi versi pelacak.".to_string())?;

    crate::companion_log(
        "INFO ",
        &format!(
            "[PLUGIN UPDATER] Replaced resources/ with plugin v{} (web_ui_updated={}).",
            clean_ver, web_ui_updated
        ),
    );

    Ok((clean_ver, web_ui_updated))
}

#[cfg(test)]
mod tests {
    use super::*;
    use flate2::write::GzEncoder;
    use flate2::Compression;

    #[test]
    fn semver_ordering_handles_beta_prereleases() {
        assert!(is_version_newer("1.0.10-beta", "1.0.9-beta"));
        assert!(is_version_newer("1.0.10-beta.1", "1.0.10-beta"));
        assert!(is_version_newer("1.0.11-beta", "1.0.10-beta.2"));
        assert!(is_version_newer("1.0.10", "1.0.10-beta"));
        assert!(!is_version_newer("1.0.10-beta", "1.0.10-beta"));
        assert!(!is_version_newer("1.0.9-beta", "1.0.10-beta"));
    }

    #[test]
    fn min_companion_version_guard_blocks_incompatible_hotfix() {
        let manifest = RemotePluginManifest {
            version: "1.1.0".to_string(),
            min_companion_version: Some("1.1.0".to_string()),
            pub_date: "2026-12-14T00:00:00Z".to_string(),
            notes: "Major update".to_string(),
            dll: PluginAssetDescriptor {
                url: "https://releases.nismara.web.id/plugin/NismaraTracker.dll?v=1.1.0".to_string(),
                sha256: "0".repeat(64),
                signature: "sig".to_string(),
                size: 1000,
            },
            web_ui: None,
        };

        let blocked = evaluate_manifest(&manifest, "1.0.10-beta", "1.0.10-beta");
        assert!(!blocked.available);
        assert!(blocked.requires_companion_update);

        let allowed = evaluate_manifest(&manifest, "1.0.10-beta", "1.1.0");
        assert!(allowed.available);
        assert!(!allowed.requires_companion_update);
    }

    #[test]
    fn bundled_vs_writable_overwrite_policy_preserves_newer_hotfix() {
        assert!(should_overwrite_writable_from_bundled("1.0.10-beta", None, false));
        assert!(should_overwrite_writable_from_bundled(
            "1.0.11-beta",
            Some("1.0.10-beta"),
            true
        ));
        assert!(!should_overwrite_writable_from_bundled(
            "1.0.10-beta",
            Some("1.0.11-beta"),
            true
        ));
        assert!(!should_overwrite_writable_from_bundled(
            "1.0.10-beta",
            Some("1.0.10-beta"),
            true
        ));
    }

    #[test]
    fn integrity_verification_rejects_bad_hash_and_bad_signature() {
        let data = b"hello nismara plugin";
        let good_hash = security::sha256_bytes_hex_upper(data);

        assert!(verify_bytes_integrity(data, &"A".repeat(64), "invalid").is_err());
        assert!(verify_bytes_integrity(data, &good_hash, "not-a-valid-minisign-sig").is_err());
    }

    #[test]
    fn tar_gz_extraction_blocks_path_traversal_and_swaps_cleanly() {
        let base = std::env::temp_dir().join(format!(
            "nismara_plugin_updater_test_{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&base);
        let target_webui = base.join("web-ui");

        // 1. Valid archive with index.html + assets/app.js
        let mut valid_gz = Vec::new();
        {
            let enc = GzEncoder::new(&mut valid_gz, Compression::default());
            let mut tar = tar::Builder::new(enc);

            let html = b"<!doctype html><html><body>ok</body></html>";
            let mut hdr = tar::Header::new_gnu();
            hdr.set_size(html.len() as u64);
            hdr.set_mode(0o644);
            hdr.set_cksum();
            tar.append_data(&mut hdr, "index.html", &html[..]).unwrap();

            let js = b"console.log('ok');";
            let mut hdr2 = tar::Header::new_gnu();
            hdr2.set_size(js.len() as u64);
            hdr2.set_mode(0o644);
            hdr2.set_cksum();
            tar.append_data(&mut hdr2, "assets/app.js", &js[..]).unwrap();
            tar.finish().unwrap();
        }

        safe_extract_tar_gz_replace(&valid_gz, &target_webui).expect("valid tar.gz should extract");
        assert!(target_webui.join("index.html").exists());
        assert!(target_webui.join("assets").join("app.js").exists());

        // 2. Malicious archive attempting path traversal (`../escape.txt`)
        let mut evil_gz = Vec::new();
        {
            let enc = GzEncoder::new(&mut evil_gz, Compression::default());
            let mut tar = tar::Builder::new(enc);
            let payload = b"evil";
            let mut hdr = tar::Header::new_gnu();
            hdr.set_size(payload.len() as u64);
            hdr.set_mode(0o644);
            hdr.set_cksum();
            // Manually craft relative parent path header bytes
            let name_bytes = b"../escape.txt";
            hdr.as_gnu_mut().unwrap().name[..name_bytes.len()].copy_from_slice(name_bytes);
            hdr.set_cksum();
            tar.append(&hdr, &payload[..]).unwrap();
            tar.finish().unwrap();
        }

        assert!(safe_extract_tar_gz_replace(&evil_gz, &target_webui).is_err());
        assert!(!base.join("escape.txt").exists());
        // Original web-ui must remain untouched after rejected archive
        assert!(target_webui.join("index.html").exists());

        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn release_url_allowlist_enforces_official_r2_host() {
        assert!(is_allowed_release_url(
            "https://releases.nismara.web.id/plugin/NismaraTracker.dll?v=1.0.10-beta"
        ));
        assert!(!is_allowed_release_url("http://releases.nismara.web.id/plugin/a.dll"));
        assert!(!is_allowed_release_url("https://evil.example.com/NismaraTracker.dll"));
    }
}
