//! Windows System Prerequisites Checker & 1-Click Installer.
//!
//! Ensures Microsoft Visual C++ 2015-2022 Redistributable (x64) >= 14.40 is installed
//! so the in-game Companion Phone (Ultralight WebKit runtime) never crashes with
//! `0xC0000005` inside `MSVCP140.dll!_Mtx_lock`.

use serde::{Deserialize, Serialize};

const VC_REDIST_URL: &str = "https://aka.ms/vs/17/release/vc_redist.x64.exe";
const MIN_VC_MAJOR: u16 = 14;
const MIN_VC_MINOR: u16 = 40;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SystemPrereqStatus {
    pub vc_redist_ok: bool,
    pub vc_redist_version: Option<String>,
    pub needs_install: bool,
    pub platform: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct InstallPrereqResult {
    pub installed: bool,
    pub reboot_recommended: bool,
    pub status: SystemPrereqStatus,
}

pub fn is_vc_version_compatible(major: u16, minor: u16) -> bool {
    major > MIN_VC_MAJOR || (major == MIN_VC_MAJOR && minor >= MIN_VC_MINOR)
}

#[cfg(target_os = "windows")]
mod win_impl {
    use super::*;
    use std::ffi::{c_void, OsStr};
    use std::fs;
    use std::os::windows::ffi::OsStrExt;
    use std::os::windows::process::CommandExt;
    use std::path::{Path, PathBuf};
    use winreg::enums::HKEY_LOCAL_MACHINE;
    use winreg::RegKey;

    const CREATE_NO_WINDOW: u32 = 0x0800_0000;

    #[repr(C)]
    struct VsFixedFileInfo {
        dw_signature: u32,
        dw_struc_version: u32,
        dw_file_version_ms: u32,
        dw_file_version_ls: u32,
        dw_product_version_ms: u32,
        dw_product_version_ls: u32,
        dw_file_flags_mask: u32,
        dw_file_flags: u32,
        dw_file_os: u32,
        dw_file_type: u32,
        dw_file_subtype: u32,
        dw_file_date_ms: u32,
        dw_file_date_ls: u32,
    }

    #[link(name = "version")]
    unsafe extern "system" {
        fn GetFileVersionInfoSizeW(lptstr_filename: *const u16, lpdw_handle: *mut u32) -> u32;
        fn GetFileVersionInfoW(
            lptstr_filename: *const u16,
            dw_handle: u32,
            dw_len: u32,
            lp_data: *mut c_void,
        ) -> i32;
        fn VerQueryValueW(
            p_block: *const c_void,
            lp_sub_block: *const u16,
            lplp_buffer: *mut *mut c_void,
            pu_len: *mut u32,
        ) -> i32;
    }

    fn to_wide_null(s: &OsStr) -> Vec<u16> {
        s.encode_wide().chain(std::iter::once(0)).collect()
    }

    pub fn query_dll_version(path: &Path) -> Option<(u16, u16, u16, u16)> {
        if !path.exists() {
            return None;
        }
        let wide_path = to_wide_null(path.as_os_str());
        let mut handle: u32 = 0;
        let size = unsafe { GetFileVersionInfoSizeW(wide_path.as_ptr(), &mut handle) };
        if size == 0 {
            return None;
        }

        let mut buf = vec![0u8; size as usize];
        let ok = unsafe {
            GetFileVersionInfoW(
                wide_path.as_ptr(),
                0,
                size,
                buf.as_mut_ptr() as *mut c_void,
            )
        };
        if ok == 0 {
            return None;
        }

        let sub_block: [u16; 2] = [b'\\' as u16, 0];
        let mut ptr: *mut c_void = std::ptr::null_mut();
        let mut len: u32 = 0;
        let q_ok = unsafe {
            VerQueryValueW(
                buf.as_ptr() as *const c_void,
                sub_block.as_ptr(),
                &mut ptr,
                &mut len,
            )
        };
        if q_ok == 0 || ptr.is_null() || (len as usize) < std::mem::size_of::<VsFixedFileInfo>() {
            return None;
        }

        let ffi = unsafe { &*(ptr as *const VsFixedFileInfo) };
        let major = ((ffi.dw_file_version_ms >> 16) & 0xFFFF) as u16;
        let minor = (ffi.dw_file_version_ms & 0xFFFF) as u16;
        let build = ((ffi.dw_file_version_ls >> 16) & 0xFFFF) as u16;
        let rev = (ffi.dw_file_version_ls & 0xFFFF) as u16;
        Some((major, minor, build, rev))
    }

    fn query_registry_vc_version() -> Option<(u16, u16, u16, u16)> {
        let hklm = RegKey::predef(HKEY_LOCAL_MACHINE);
        let key = hklm
            .open_subkey("SOFTWARE\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\x64")
            .ok()?;
        let installed: u32 = key.get_value("Installed").unwrap_or(0);
        if installed == 0 {
            return None;
        }
        let major: u32 = key.get_value("Major").ok()?;
        let minor: u32 = key.get_value("Minor").ok()?;
        let bld: u32 = key.get_value("Bld").unwrap_or(0);
        let rbld: u32 = key.get_value("Rbld").unwrap_or(0);
        Some((major as u16, minor as u16, bld as u16, rbld as u16))
    }

    fn get_system32_dir() -> PathBuf {
        if let Ok(sys_root) = std::env::var("SystemRoot") {
            let trimmed = sys_root.trim();
            if !trimmed.is_empty() {
                return PathBuf::from(trimmed).join("System32");
            }
        }
        PathBuf::from(r"C:\Windows\System32")
    }

    pub fn check_windows_prereqs() -> SystemPrereqStatus {
        let sys32 = get_system32_dir();
        let required_dlls = [
            "MSVCP140.dll",
            "MSVCP140_ATOMIC_WAIT.dll",
            "MSVCP140_2.dll",
            "VCRUNTIME140.dll",
            "VCRUNTIME140_1.dll",
        ];
        let all_dlls_present = required_dlls.iter().all(|name| sys32.join(name).exists());

        let version_tuple = query_dll_version(&sys32.join("MSVCP140.dll"))
            .or_else(query_registry_vc_version);

        let (vc_redist_ok, vc_redist_version) = match version_tuple {
            Some((maj, min, bld, rev)) => (
                all_dlls_present && is_vc_version_compatible(maj, min),
                Some(format!("{}.{}.{}.{}", maj, min, bld, rev)),
            ),
            None => (false, None),
        };

        SystemPrereqStatus {
            vc_redist_ok,
            vc_redist_version,
            needs_install: !vc_redist_ok,
            platform: "windows".to_string(),
        }
    }

    pub fn install_windows_vc_redist() -> Result<InstallPrereqResult, String> {
        if crate::is_process_running("eurotrucks2") || crate::is_process_running("amtrucks") {
            return Err(
                "Tutup game ETS2 atau ATS terlebih dahulu sebelum memasang komponen sistem."
                    .to_string(),
            );
        }

        let temp_path = std::env::temp_dir().join("nismara_vc_redist_x64.exe");
        let _ = fs::remove_file(&temp_path);

        crate::companion_log(
            "INFO ",
            "[PREREQ] Downloading Microsoft Visual C++ 2015-2022 Redistributable (x64)...",
        );

        let temp_str = temp_path.to_string_lossy().to_string();
        let dl_out = std::process::Command::new("curl.exe")
            .args([
                "-fsSL",
                "--proto",
                "=https",
                "--max-time",
                "120",
                "--max-filesize",
                "62914560",
                "-o",
                &temp_str,
                VC_REDIST_URL,
            ])
            .creation_flags(CREATE_NO_WINDOW)
            .output()
            .map_err(|_| "Gagal memulai unduhan komponen sistem.".to_string())?;

        if !dl_out.status.success() || !temp_path.exists() {
            let _ = fs::remove_file(&temp_path);
            return Err(
                "Gagal mengunduh paket Visual C++ resmi Microsoft. Periksa koneksi internet Anda."
                    .to_string(),
            );
        }

        // Basic sanity check: PE header ("MZ") and > 1 MB
        let meta = fs::metadata(&temp_path)
            .map_err(|_| "Berkas unduhan komponen sistem tidak ditemukan.".to_string())?;
        let head = fs::read(&temp_path)
            .ok()
            .and_then(|b| if b.len() >= 2 { Some([b[0], b[1]]) } else { None });
        if meta.len() < 1_000_000 || head != Some([b'M', b'Z']) {
            let _ = fs::remove_file(&temp_path);
            return Err("Berkas unduhan komponen sistem tidak valid. Silakan coba lagi.".to_string());
        }

        // Launch official installer elevated (UAC prompt) in passive mode so user sees Microsoft's clean progress bar
        let escaped_path = temp_str.replace('\'', "''");
        let ps_cmd = format!(
            "$p = Start-Process -FilePath '{}' -ArgumentList '/install','/passive','/norestart' -Verb RunAs -Wait -PassThru; exit $p.ExitCode",
            escaped_path
        );

        let run_out = std::process::Command::new("powershell.exe")
            .args(["-NoProfile", "-NonInteractive", "-Command", &ps_cmd])
            .creation_flags(CREATE_NO_WINDOW)
            .output()
            .map_err(|_| {
                let _ = fs::remove_file(&temp_path);
                "Gagal menjalankan pemasang komponen sistem.".to_string()
            })?;

        let _ = fs::remove_file(&temp_path);

        let exit_code = run_out.status.code().unwrap_or(-1);
        let reboot_recommended = exit_code == 3010;

        // 0 = OK, 3010 = OK (reboot recommended), 1638 = newer version already installed
        let status = check_windows_prereqs();
        if exit_code == 0 || exit_code == 3010 || exit_code == 1638 || status.vc_redist_ok {
            crate::companion_log(
                "INFO ",
                &format!(
                    "[PREREQ] VC++ Redistributable install finished (exit={}, version={:?}, ok={}).",
                    exit_code, status.vc_redist_version, status.vc_redist_ok
                ),
            );
            return Ok(InstallPrereqResult {
                installed: status.vc_redist_ok || exit_code == 0 || exit_code == 3010,
                reboot_recommended,
                status,
            });
        }

        if exit_code == 1602 || exit_code == 1223 || exit_code == 1 {
            return Err(
                "Pemasangan dibatalkan. Klik Pasang Sekarang kapan saja untuk menyelesaikan pemasangan."
                    .to_string(),
            );
        }

        Err(format!(
            "Pemasangan komponen sistem belum selesai (kode {}). Coba jalankan ulang atau restart komputer.",
            exit_code
        ))
    }
}

pub fn check_system_prereqs_blocking() -> SystemPrereqStatus {
    #[cfg(target_os = "windows")]
    {
        win_impl::check_windows_prereqs()
    }
    #[cfg(not(target_os = "windows"))]
    {
        SystemPrereqStatus {
            vc_redist_ok: true,
            vc_redist_version: None,
            needs_install: false,
            platform: std::env::consts::OS.to_string(),
        }
    }
}

pub fn install_vc_redist_blocking() -> Result<InstallPrereqResult, String> {
    #[cfg(target_os = "windows")]
    {
        win_impl::install_windows_vc_redist()
    }
    #[cfg(not(target_os = "windows"))]
    {
        Ok(InstallPrereqResult {
            installed: true,
            reboot_recommended: false,
            status: check_system_prereqs_blocking(),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn vc_version_threshold_requires_14_40_or_newer() {
        assert!(!is_vc_version_compatible(14, 0));
        assert!(!is_vc_version_compatible(14, 38));
        assert!(!is_vc_version_compatible(14, 39));
        assert!(is_vc_version_compatible(14, 40));
        assert!(is_vc_version_compatible(14, 44));
        assert!(is_vc_version_compatible(14, 51));
        assert!(is_vc_version_compatible(15, 0));
    }

    #[cfg(target_os = "windows")]
    #[test]
    fn windows_prereq_check_reads_system_msvcp140_version() {
        let status = check_system_prereqs_blocking();
        assert_eq!(status.platform, "windows");
        assert!(status.vc_redist_version.is_some());
    }
}
