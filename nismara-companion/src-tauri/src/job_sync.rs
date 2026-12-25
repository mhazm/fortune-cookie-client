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

    for (path, json_body, summary) in entries {
        // Strip `routePath` before uploading to server (zero server route bandwidth);
        // `journalProof` HMAC does not hash `routePath`, so stripping keeps proof 100% valid.
        let mut extracted_route_points: Vec<serde_json::Value> = Vec::new();
        let mut extracted_draft_url: Option<String> = None;
        let mut send_body = json_body.clone();
        if summary.end_event == "complete" {
            if let Ok(mut body_val) = serde_json::from_str::<serde_json::Value>(&json_body) {
                if let Some(obj) = body_val.as_object_mut() {
                    if let Some(durl) = obj
                        .get("draftRouteUrl")
                        .and_then(|v| v.as_str())
                        .map(|s| s.trim().to_string())
                        .filter(|s| !s.is_empty())
                    {
                        extracted_draft_url = Some(durl);
                    }
                    if let Some(pts) = obj
                        .remove("routePath")
                        .and_then(|v| v.as_array().cloned())
                    {
                        if !pts.is_empty() || extracted_draft_url.is_some() {
                            extracted_route_points = pts;
                            obj.insert(
                                "routeUploadMode".to_string(),
                                serde_json::Value::String("direct_r2".to_string()),
                            );
                            obj.insert(
                                "routePointsCount".to_string(),
                                serde_json::json!(extracted_route_points.len()),
                            );
                            send_body = body_val.to_string();
                        }
                    }
                }
            }
        }

        match security::perform_signed_http(
            "POST",
            "/api/tracker/jobs/sync-offline",
            Some(&send_body),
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
                    if !extracted_route_points.is_empty() || extracted_draft_url.is_some() {
                        let job_id = parsed
                            .as_ref()
                            .and_then(|v| v.get("data"))
                            .and_then(|d| d.get("jobId"))
                            .and_then(|id| {
                                id.as_str()
                                    .map(|s| s.to_string())
                                    .or_else(|| id.as_i64().map(|n| n.to_string()))
                            })
                            .unwrap_or_default();
                        if !job_id.is_empty() {
                            crate::route_upload::enqueue_pending_route_file(
                                data_dir,
                                &job_id,
                                &summary.game_id,
                                &extracted_route_points,
                                extracted_draft_url.as_deref(),
                            );
                        }
                    }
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

fn json_string_field(v: &serde_json::Value, key: &str) -> String {
    v.get(key)
        .and_then(|x| {
            x.as_str()
                .map(|s| s.trim().to_string())
                .or_else(|| x.as_i64().map(|n| n.to_string()))
        })
        .unwrap_or_default()
}

fn json_f64_field(v: &serde_json::Value, key: &str) -> f64 {
    v.get(key)
        .and_then(|x| x.as_f64())
        .filter(|n| n.is_finite())
        .unwrap_or(0.0)
}

/// Hydrates fresher active job progress from local encrypted `data/jobs/active_{ets2,ats}.nsmjob`
/// onto the `/api/tracker/me` `ongoingJob.checkpoint` payload so the Active Delivery card always
/// shows up-to-date distance, fuel, damage, and passenger satisfaction even before the 15-min cloud snapshot.
pub fn hydrate_ongoing_job_from_local_vault(
    profile_json: &mut serde_json::Value,
    data_dir: &Path,
    driver_token: &str,
) {
    if driver_token.trim().is_empty() {
        return;
    }

    let ongoing = if profile_json
        .get("driver")
        .and_then(|d| d.get("ongoingJob"))
        .map(|o| o.is_object())
        .unwrap_or(false)
    {
        profile_json
            .get_mut("driver")
            .and_then(|d| d.get_mut("ongoingJob"))
    } else if profile_json
        .get("data")
        .and_then(|d| d.get("driver"))
        .and_then(|d| d.get("ongoingJob"))
        .map(|o| o.is_object())
        .unwrap_or(false)
    {
        profile_json
            .get_mut("data")
            .and_then(|d| d.get_mut("driver"))
            .and_then(|d| d.get_mut("ongoingJob"))
    } else if profile_json
        .get("data")
        .and_then(|d| d.get("ongoingJob"))
        .map(|o| o.is_object())
        .unwrap_or(false)
    {
        profile_json
            .get_mut("data")
            .and_then(|d| d.get_mut("ongoingJob"))
    } else if profile_json
        .get("ongoingJob")
        .map(|o| o.is_object())
        .unwrap_or(false)
    {
        profile_json.get_mut("ongoingJob")
    } else {
        None
    };

    let Some(ongoing_obj) = ongoing.and_then(|v| v.as_object_mut()) else {
        return;
    };

    let job_id = ongoing_obj
        .get("jobId")
        .and_then(|v| {
            v.as_str()
                .map(|s| s.trim().to_string())
                .or_else(|| v.as_i64().map(|n| n.to_string()))
        })
        .unwrap_or_default();
    let client_uuid = ongoing_obj
        .get("clientJobUuid")
        .and_then(|v| v.as_str())
        .map(|s| s.trim().to_string())
        .unwrap_or_default();
    let src_city = ongoing_obj
        .get("sourceCity")
        .and_then(|v| v.as_str())
        .unwrap_or("")
        .trim()
        .to_string();
    let dst_city = ongoing_obj
        .get("destinationCity")
        .and_then(|v| v.as_str())
        .unwrap_or("")
        .trim()
        .to_string();
    let cargo_name = ongoing_obj
        .get("cargoName")
        .and_then(|v| v.as_str())
        .unwrap_or("")
        .trim()
        .to_string();
    let job_cat = ongoing_obj
        .get("jobCategory")
        .and_then(|v| v.as_str())
        .unwrap_or("truck")
        .trim()
        .to_string();

    let jobs_dir = data_dir.join("jobs");
    for fname in ["active_ets2.nsmjob", "active_ats.nsmjob"] {
        let path = jobs_dir.join(fname);
        let Ok(sealed) = fs::read_to_string(&path) else {
            continue;
        };
        let Some(plaintext) = security::unseal_job_vault_blob(&sealed, driver_token) else {
            continue;
        };
        let Ok(doc) = serde_json::from_str::<serde_json::Value>(&plaintext) else {
            continue;
        };
        let Some(state) = doc.get("state").filter(|s| s.is_object()) else {
            continue;
        };

        let v_job_id = json_string_field(&doc, "serverJobId");
        let v_uuid = json_string_field(&doc, "clientJobUuid");
        let v_src = json_string_field(&doc, "sourceCity");
        let v_dst = json_string_field(&doc, "destinationCity");
        let v_cargo = json_string_field(&doc, "cargoName");
        let v_cat = json_string_field(&doc, "jobCategory");

        let matched = (!job_id.is_empty() && !v_job_id.is_empty() && job_id == v_job_id)
            || (!client_uuid.is_empty() && !v_uuid.is_empty() && client_uuid == v_uuid)
            || (!src_city.is_empty()
                && !dst_city.is_empty()
                && src_city.eq_ignore_ascii_case(&v_src)
                && dst_city.eq_ignore_ascii_case(&v_dst)
                && (job_cat == "coach"
                    || v_cat == "coach"
                    || cargo_name.eq_ignore_ascii_case(&v_cargo)));

        if !matched {
            continue;
        }

        let local_driven = json_f64_field(state, "drivenDistanceKm").max(0.0);
        let local_fuel = json_f64_field(state, "fuelUsedLiters").max(0.0);
        let local_veh_dmg = json_f64_field(state, "accumVehicleDamage").clamp(0.0, 10.0);
        let local_trl_dmg = json_f64_field(state, "accumTrailerDamage").clamp(0.0, 10.0);
        let local_crg_dmg = json_f64_field(state, "accumCargoDamage").clamp(0.0, 1.0);
        let local_stage = state
            .get("coachCurrentStage")
            .and_then(|v| v.as_u64())
            .unwrap_or(0);
        let local_sat_raw = json_f64_field(state, "coachSatisfaction");
        let local_sat_pct = if local_sat_raw > 0.0 && local_sat_raw <= 1.0 {
            local_sat_raw * 100.0
        } else if local_sat_raw > 1.0 {
            local_sat_raw.clamp(0.0, 100.0)
        } else {
            100.0
        };
        let local_planned = json_f64_field(&doc, "plannedDistanceKm").max(0.0);

        if local_planned > 0.0 {
            let cur_planned = ongoing_obj
                .get("plannedDistanceKm")
                .and_then(|v| v.as_f64())
                .unwrap_or(0.0);
            if cur_planned <= 0.0 {
                ongoing_obj.insert("plannedDistanceKm".to_string(), serde_json::json!(local_planned));
            }
        }

        let cp_entry = ongoing_obj
            .entry("checkpoint".to_string())
            .or_insert_with(|| serde_json::json!({}));
        if !cp_entry.is_object() {
            *cp_entry = serde_json::json!({});
        }
        if let Some(cp) = cp_entry.as_object_mut() {
            let cur_driven = cp.get("drivenDistanceKm").and_then(|v| v.as_f64()).unwrap_or(0.0);
            let cur_fuel = cp.get("fuelUsedLiters").and_then(|v| v.as_f64()).unwrap_or(0.0);
            let cur_veh = cp.get("accumVehicleDamage").and_then(|v| v.as_f64()).unwrap_or(0.0);
            let cur_trl = cp.get("accumTrailerDamage").and_then(|v| v.as_f64()).unwrap_or(0.0);
            let cur_crg = cp.get("accumCargoDamage").and_then(|v| v.as_f64()).unwrap_or(0.0);
            let cur_stage = cp.get("currentStage").and_then(|v| v.as_u64()).unwrap_or(0);

            cp.insert("drivenDistanceKm".to_string(), serde_json::json!(cur_driven.max(local_driven)));
            cp.insert("fuelUsedLiters".to_string(), serde_json::json!(cur_fuel.max(local_fuel)));
            cp.insert("accumVehicleDamage".to_string(), serde_json::json!(cur_veh.max(local_veh_dmg)));
            cp.insert("accumTrailerDamage".to_string(), serde_json::json!(cur_trl.max(local_trl_dmg)));
            cp.insert("accumCargoDamage".to_string(), serde_json::json!(cur_crg.max(local_crg_dmg)));
            cp.insert("currentStage".to_string(), serde_json::json!(cur_stage.max(local_stage)));
            if local_driven >= cur_driven && (job_cat == "coach" || v_cat == "coach") {
                cp.insert("passengerSatisfaction".to_string(), serde_json::json!(local_sat_pct));
            }
        }
        break;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hydrate_ongoing_job_merges_fresher_local_vault_monotonically() {
        let temp_dir = std::env::temp_dir().join(format!(
            "nismara_job_sync_hydrate_{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&temp_dir);
        let jobs_dir = temp_dir.join("jobs");
        fs::create_dir_all(&jobs_dir).expect("create jobs dir");

        let token = "test-driver-token-12345";
        let vault_doc = serde_json::json!({
            "serverJobId": "89",
            "clientJobUuid": "uuid-89",
            "sourceCity": "Sevilla",
            "destinationCity": "Málaga",
            "cargoName": "Rye",
            "plannedDistanceKm": 223,
            "jobCategory": "truck",
            "state": {
                "drivenDistanceKm": 187.2,
                "fuelUsedLiters": 64.5,
                "accumVehicleDamage": 0.02,
                "accumTrailerDamage": 0.0,
                "accumCargoDamage": 0.05
            }
        });
        let sealed = security::seal_job_vault_blob(&vault_doc.to_string(), token).expect("seal");
        fs::write(jobs_dir.join("active_ets2.nsmjob"), sealed).expect("write vault");

        let mut profile = serde_json::json!({
            "success": true,
            "driver": {
                "ongoingJob": {
                    "jobId": "89",
                    "sourceCity": "Sevilla",
                    "destinationCity": "Málaga",
                    "cargoName": "Rye",
                    "plannedDistanceKm": 0,
                    "checkpoint": null
                }
            }
        });

        hydrate_ongoing_job_from_local_vault(&mut profile, &temp_dir, token);

        let oj = &profile["driver"]["ongoingJob"];
        assert_eq!(oj["plannedDistanceKm"].as_f64().unwrap(), 223.0);
        assert!((oj["checkpoint"]["drivenDistanceKm"].as_f64().unwrap() - 187.2).abs() < 0.01);
        assert!((oj["checkpoint"]["fuelUsedLiters"].as_f64().unwrap() - 64.5).abs() < 0.01);
        assert!((oj["checkpoint"]["accumVehicleDamage"].as_f64().unwrap() - 0.02).abs() < 0.001);
        assert!((oj["checkpoint"]["accumCargoDamage"].as_f64().unwrap() - 0.05).abs() < 0.001);

        // Verify cumulative vehicle/trailer damage > 100% (e.g. 110% after F7 repair) is preserved
        let vault_doc_over100 = serde_json::json!({
            "serverJobId": "89",
            "clientJobUuid": "uuid-89",
            "sourceCity": "Sevilla",
            "destinationCity": "Málaga",
            "cargoName": "Rye",
            "plannedDistanceKm": 223,
            "jobCategory": "truck",
            "state": {
                "drivenDistanceKm": 210.0,
                "fuelUsedLiters": 70.0,
                "accumVehicleDamage": 1.1,
                "accumTrailerDamage": 1.25,
                "accumCargoDamage": 1.4
            }
        });
        let sealed2 = security::seal_job_vault_blob(&vault_doc_over100.to_string(), token).expect("seal2");
        fs::write(jobs_dir.join("active_ets2.nsmjob"), sealed2).expect("write vault2");
        hydrate_ongoing_job_from_local_vault(&mut profile, &temp_dir, token);
        let oj2 = &profile["driver"]["ongoingJob"];
        assert!((oj2["checkpoint"]["accumVehicleDamage"].as_f64().unwrap() - 1.1).abs() < 0.001);
        assert!((oj2["checkpoint"]["accumTrailerDamage"].as_f64().unwrap() - 1.25).abs() < 0.001);
        assert!((oj2["checkpoint"]["accumCargoDamage"].as_f64().unwrap() - 1.0).abs() < 0.001);

        let _ = fs::remove_dir_all(&temp_dir);
    }
}
