use serde::{Deserialize, Serialize};
use std::fs;
use std::path::{Path, PathBuf};

use crate::security;

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct PendingOfflineJobSummary {
    pub client_job_uuid: String,
    pub game_id: String,
    pub job_category: String,
    pub source_city: String,
    pub destination_city: String,
    pub cargo_name: String,
    pub distance_km: f64,
    pub end_event: String,
    pub ended_at_sec: i64,
    pub file_name: String,
}

#[derive(Serialize, Deserialize, Clone, Debug, Default)]
pub struct OfflineSyncReport {
    pub total: usize,
    pub synced: usize,
    pub failed: usize,
    pub quarantined: usize,
    pub skipped_game_running: bool,
    pub skipped_locked: bool,
    pub remaining: usize,
    pub last_error: String,
}

struct ScopedOutboxSyncLock {
    #[cfg(target_os = "windows")]
    handle: *mut core::ffi::c_void,
    #[cfg(not(target_os = "windows"))]
    lock_path: PathBuf,
    locked: bool,
}

impl ScopedOutboxSyncLock {
    fn try_acquire(data_dir: &Path) -> Self {
        #[cfg(target_os = "windows")]
        {
            let _ = data_dir;
            use std::ptr;
            use windows_sys::Win32::Foundation::{CloseHandle, WAIT_ABANDONED, WAIT_OBJECT_0};
            use windows_sys::Win32::System::Threading::{CreateMutexW, WaitForSingleObject};

            let to_wide = |s: &str| -> Vec<u16> {
                s.encode_utf16().chain(std::iter::once(0)).collect()
            };
            let global_name = to_wide("Global\\NismaraOutboxSyncLock");
            let local_name = to_wide("Local\\NismaraOutboxSyncLock");

            unsafe {
                let mut h = CreateMutexW(ptr::null(), 0, global_name.as_ptr());
                if h.is_null() {
                    h = CreateMutexW(ptr::null(), 0, local_name.as_ptr());
                }
                if !h.is_null() {
                    let wait = WaitForSingleObject(h, 0);
                    if wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED {
                        return Self {
                            handle: h,
                            locked: true,
                        };
                    }
                    CloseHandle(h);
                }
            }
            Self {
                handle: ptr::null_mut(),
                locked: false,
            }
        }

        #[cfg(not(target_os = "windows"))]
        {
            let lock_path = data_dir.join(".outbox_sync.lock");
            let created = fs::OpenOptions::new()
                .write(true)
                .create_new(true)
                .open(&lock_path)
                .is_ok();
            Self {
                lock_path,
                locked: created,
            }
        }
    }

    fn is_locked(&self) -> bool {
        self.locked
    }
}

impl Drop for ScopedOutboxSyncLock {
    fn drop(&mut self) {
        if !self.locked {
            return;
        }
        #[cfg(target_os = "windows")]
        {
            use windows_sys::Win32::Foundation::CloseHandle;
            use windows_sys::Win32::System::Threading::ReleaseMutex;
            if !self.handle.is_null() {
                unsafe {
                    ReleaseMutex(self.handle);
                    CloseHandle(self.handle);
                }
                self.handle = std::ptr::null_mut();
            }
        }
        #[cfg(not(target_os = "windows"))]
        {
            let _ = fs::remove_file(&self.lock_path);
        }
        self.locked = false;
    }
}

pub fn count_pending_outbox_files(data_dir: &Path) -> usize {
    let pending_dir = data_dir.join("pending_jobs");
    let Ok(entries) = fs::read_dir(&pending_dir) else {
        return 0;
    };
    entries
        .flatten()
        .filter(|e| {
            e.path().is_file()
                && e.path()
                    .extension()
                    .and_then(|ext| ext.to_str())
                    .map(|ext| ext.eq_ignore_ascii_case("nsmjob"))
                    .unwrap_or(false)
        })
        .count()
}

fn load_outbox_entries(data_dir: &Path, driver_token: &str) -> Vec<(PathBuf, String, PendingOfflineJobSummary)> {
    let pending_dir = data_dir.join("pending_jobs");
    let mut items = Vec::new();
    let Ok(read_dir) = fs::read_dir(&pending_dir) else {
        return items;
    };

    for entry in read_dir.flatten() {
        let path = entry.path();
        if !path.is_file() {
            continue;
        }
        let is_nsmjob = path
            .extension()
            .and_then(|ext| ext.to_str())
            .map(|ext| ext.eq_ignore_ascii_case("nsmjob"))
            .unwrap_or(false);
        if !is_nsmjob {
            continue; // Strictly ignore .tmp files
        }

        let Ok(sealed) = fs::read_to_string(&path) else {
            continue;
        };
        let Some(plaintext) = security::unseal_job_vault_blob(&sealed, driver_token) else {
            continue;
        };
        let Ok(val) = serde_json::from_str::<serde_json::Value>(&plaintext) else {
            continue;
        };

        let summary = PendingOfflineJobSummary {
            client_job_uuid: val
                .get("clientJobUuid")
                .and_then(|v| v.as_str())
                .unwrap_or_default()
                .to_string(),
            game_id: val
                .get("gameId")
                .and_then(|v| v.as_str())
                .unwrap_or("1")
                .to_string(),
            job_category: val
                .get("jobCategory")
                .and_then(|v| v.as_str())
                .unwrap_or("truck")
                .to_string(),
            source_city: val
                .get("sourceCity")
                .and_then(|v| v.as_str())
                .unwrap_or("Unknown")
                .to_string(),
            destination_city: val
                .get("destinationCity")
                .and_then(|v| v.as_str())
                .unwrap_or("Unknown")
                .to_string(),
            cargo_name: val
                .get("cargoName")
                .and_then(|v| v.as_str())
                .unwrap_or("Cargo")
                .to_string(),
            distance_km: val
                .get("distanceKm")
                .and_then(|v| v.as_f64())
                .unwrap_or(0.0),
            end_event: val
                .get("endEvent")
                .and_then(|v| v.as_str())
                .unwrap_or("complete")
                .to_string(),
            ended_at_sec: val
                .get("endedAtSec")
                .and_then(|v| v.as_i64())
                .unwrap_or(0),
            file_name: path
                .file_name()
                .and_then(|n| n.to_str())
                .unwrap_or_default()
                .to_string(),
        };

        items.push((path, plaintext, summary));
    }

    items.sort_by_key(|(_, _, s)| s.ended_at_sec);
    items
}

pub fn list_pending_offline_jobs(data_dir: &Path, driver_token: &str) -> Vec<PendingOfflineJobSummary> {
    if driver_token.trim().is_empty() {
        return Vec::new();
    }
    load_outbox_entries(data_dir, driver_token)
        .into_iter()
        .map(|(_, _, summary)| summary)
        .collect()
}

fn quarantine_file(data_dir: &Path, file_path: &Path) {
    let qdir = data_dir.join("quarantine_jobs");
    let _ = fs::create_dir_all(&qdir);
    if let Some(fname) = file_path.file_name() {
        let dest = qdir.join(fname);
        if fs::rename(file_path, &dest).is_err() {
            let _ = fs::copy(file_path, &dest);
            let _ = fs::remove_file(file_path);
        }
    }
}

pub fn sync_pending_offline_jobs(
    data_dir: &Path,
    driver_token: &str,
    companion_version: &str,
    skip_if_game_running: bool,
    game_is_running: bool,
) -> OfflineSyncReport {
    let mut report = OfflineSyncReport::default();
    if driver_token.trim().is_empty() {
        report.remaining = count_pending_outbox_files(data_dir);
        return report;
    }

    if skip_if_game_running && game_is_running {
        report.skipped_game_running = true;
        report.remaining = count_pending_outbox_files(data_dir);
        return report;
    }

    let lock = ScopedOutboxSyncLock::try_acquire(data_dir);
    if !lock.is_locked() {
        report.skipped_locked = true;
        report.remaining = count_pending_outbox_files(data_dir);
        return report;
    }

    let entries = load_outbox_entries(data_dir, driver_token);
    report.total = entries.len();
    if entries.is_empty() {
        report.remaining = 0;
        return report;
    }

    for (path, json_body, _summary) in entries {
        match security::perform_signed_http(
            "POST",
            "/api/tracker/jobs/sync-offline",
            Some(&json_body),
            Some(driver_token),
            companion_version,
            None,
        ) {
            Ok(resp) => {
                let parsed = serde_json::from_str::<serde_json::Value>(&resp.body).ok();
                let is_ok = resp.status == 200
                    && parsed
                        .as_ref()
                        .and_then(|v| v.get("success"))
                        .and_then(|v| v.as_bool())
                        .unwrap_or(false);

                if is_ok {
                    let _ = fs::remove_file(&path);
                    report.synced += 1;
                } else if resp.status == 403 || resp.status == 400 {
                    let err_code = parsed
                        .as_ref()
                        .and_then(|v| v.get("errorCode"))
                        .and_then(|v| v.as_str())
                        .unwrap_or("");
                    let err_msg = parsed
                        .as_ref()
                        .and_then(|v| v.get("error"))
                        .and_then(|v| v.as_str())
                        .unwrap_or("Ditolak oleh server");

                    if err_code == "INVALID_JOB_PROOF" || resp.status == 400 {
                        quarantine_file(data_dir, &path);
                        report.quarantined += 1;
                        report.last_error = err_msg.to_string();
                    } else {
                        report.failed += 1;
                        report.last_error = err_msg.to_string();
                        break;
                    }
                } else {
                    report.failed += 1;
                    report.last_error = format!("Server HTTP {}", resp.status);
                    break;
                }
            }
            Err(err) => {
                report.failed += 1;
                report.last_error = err;
                break;
            }
        }
    }

    report.remaining = count_pending_outbox_files(data_dir);
    report
}
