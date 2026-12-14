//! Nismara Storing Unit IPC Bridge & Dispatcher Coordinator.
//!
//! Runs inside Nismara Companion (including Ultra-Low-Power Tray Mode):
//! - Watches `%LOCALAPPDATA%\Nismara Companion\data\storing_command.json`
//! - Communicates with `nismara-tracker-server` `/api/tracker/storing/*` using HMAC-SHA256 signing
//! - Invokes `sii_dispatcher` strictly using server-validated active SPK cities & discovered save slots
//! - Publishes state atomically to `storing_state.json` (zero disk writes when idle)

use std::path::PathBuf;
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

use crate::sii_dispatcher::{self, DispatchResult, SaveSlotInfo};

const COMMAND_FILE: &str = "storing_command.json";
const STATE_FILE: &str = "storing_state.json";

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct StoringCommand {
    #[serde(default)]
    seq: u64,
    #[serde(default)]
    action: String,
    #[serde(default)]
    game_id: String,
    #[serde(default)]
    active_profile_dir: String,
    #[serde(default)]
    active_job_id: String,
    #[serde(default)]
    order_id: String,
    #[serde(default)]
    save_path: String,
    #[serde(default)]
    market_mode: String,
    #[serde(default)]
    job_id: String,
    #[serde(default)]
    message: String,
    #[serde(default)]
    current_city: String,
}

#[derive(Clone, Debug, Serialize, Default)]
#[serde(rename_all = "camelCase")]
struct ActionResult {
    seq: u64,
    action: String,
    ok: bool,
    message: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    dispatch_info: Option<DispatchResult>,
    at_ms: u64,
}

#[derive(Clone, Debug, Default)]
struct StoringRuntimeState {
    board_data: Value,
    save_slots: Vec<SaveSlotInfo>,
    game_id: String,
    active_profile_dir: String,
    busy: bool,
    last_error: String,
    last_result: Option<ActionResult>,
    last_written_sig: String,
}

fn state_store() -> &'static Mutex<StoringRuntimeState> {
    static STORE: OnceLock<Mutex<StoringRuntimeState>> = OnceLock::new();
    STORE.get_or_init(|| {
        Mutex::new(StoringRuntimeState {
            board_data: json!({
                "access": { "canAccess": false, "tier": "none", "canModerate": false, "isOnCooldown": false },
                "openOrders": [],
                "activeOrder": null,
                "matchingJob": null,
                "stats": { "completedDeliveries": 0, "totalEarnings": 0, "avgRating": null }
            }),
            save_slots: Vec::new(),
            game_id: "1".to_string(),
            active_profile_dir: String::new(),
            busy: false,
            last_error: String::new(),
            last_result: None,
            last_written_sig: String::new(),
        })
    })
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

fn normalize_game_digit(raw: &str) -> &'static str {
    let lower = raw.trim().to_ascii_lowercase();
    if lower == "2" || lower == "ats" || lower == "amtrucks" {
        "2"
    } else {
        "1"
    }
}

fn game_header_tag(digit: &str) -> &'static str {
    if digit == "2" { "ats" } else { "ets2" }
}

fn write_state_file() {
    let mut guard = state_store().lock().unwrap_or_else(|e| e.into_inner());
    let sig_payload = json!({
        "access": guard.board_data.get("access").cloned().unwrap_or(Value::Null),
        "openOrders": guard.board_data.get("openOrders").cloned().unwrap_or_else(|| json!([])),
        "activeOrder": guard.board_data.get("activeOrder").cloned().unwrap_or(Value::Null),
        "matchingJob": guard.board_data.get("matchingJob").cloned().unwrap_or(Value::Null),
        "stats": guard.board_data.get("stats").cloned().unwrap_or(Value::Null),
        "saveSlots": guard.save_slots,
        "gameId": guard.game_id,
        "busy": guard.busy,
        "lastError": guard.last_error,
        "lastActionResult": guard.last_result,
    });
    let sig = sig_payload.to_string();
    if guard.last_written_sig == sig {
        return;
    }

    let mut full = sig_payload;
    if let Some(obj) = full.as_object_mut() {
        obj.insert("updatedAt".to_string(), json!(now_ms()));
    }

    let path = crate::get_companion_data_dir().join(STATE_FILE);
    let tmp = path.with_extension("json.tmp");
    if std::fs::write(&tmp, full.to_string()).is_ok() && std::fs::rename(&tmp, &path).is_ok() {
        guard.last_written_sig = sig;
    }
}

fn set_busy(busy: bool) {
    {
        let mut guard = state_store().lock().unwrap_or_else(|e| e.into_inner());
        guard.busy = busy;
    }
    write_state_file();
}

fn set_action_result(
    seq: u64,
    action: &str,
    ok: bool,
    message: String,
    dispatch_info: Option<DispatchResult>,
) {
    {
        let mut guard = state_store().lock().unwrap_or_else(|e| e.into_inner());
        guard.busy = false;
        guard.last_error = if ok { String::new() } else { message.clone() };
        guard.last_result = Some(ActionResult {
            seq,
            action: action.to_string(),
            ok,
            message,
            dispatch_info,
            at_ms: now_ms(),
        });
    }
    write_state_file();
}

fn call_storing_api(
    method: &str,
    endpoint: &str,
    body: Option<Value>,
    game_digit: &str,
) -> Result<Value, String> {
    let token = crate::resolve_driver_token_with_migration();
    if token.trim().is_empty() {
        return Err("Akun belum masuk. Silakan login lewat aplikasi Nismara Companion terlebih dahulu.".to_string());
    }
    let body_str = body.map(|v| v.to_string());
    let resp = crate::security::perform_signed_http(
        method,
        endpoint,
        body_str.as_deref(),
        Some(token.as_str()),
        env!("CARGO_PKG_VERSION"),
        Some(game_header_tag(game_digit)),
    )?;

    let parsed: Value = serde_json::from_str(&resp.body).unwrap_or_else(|_| json!({}));
    let is_ok = resp.status >= 200
        && resp.status < 300
        && parsed.get("success").and_then(|v| v.as_bool()).unwrap_or(false);

    if !is_ok {
        let err_msg = parsed
            .get("error")
            .or_else(|| parsed.get("message"))
            .and_then(|v| v.as_str())
            .map(|s| s.trim().to_string())
            .filter(|s| !s.is_empty())
            .unwrap_or_else(|| "Permintaan tidak dapat diproses saat ini. Coba beberapa saat lagi.".to_string());
        return Err(err_msg);
    }

    Ok(parsed)
}

fn refresh_board_and_saves(game_digit: &str, profile_hint: &str) -> Result<Value, String> {
    let endpoint = format!("/api/tracker/storing/board?gameId={}", game_digit);
    let resp = call_storing_api("GET", &endpoint, None, game_digit)?;
    let data = resp.get("data").cloned().unwrap_or_else(|| json!({}));

    let hint_opt = if profile_hint.trim().is_empty() {
        None
    } else {
        Some(profile_hint.trim())
    };
    let slots = sii_dispatcher::discover_save_slots(game_digit, hint_opt);

    {
        let mut guard = state_store().lock().unwrap_or_else(|e| e.into_inner());
        guard.board_data = data.clone();
        guard.save_slots = slots;
        guard.game_id = game_digit.to_string();
        if !profile_hint.trim().is_empty() {
            guard.active_profile_dir = profile_hint.trim().to_string();
        }
        guard.last_error.clear();
    }
    write_state_file();
    Ok(data)
}

fn validate_safe_order_id(order_id: &str) -> Result<String, String> {
    let trimmed = order_id.trim();
    if trimmed.len() == 24 && trimmed.bytes().all(|b| b.is_ascii_hexdigit()) {
        Ok(trimmed.to_string())
    } else {
        Err("Nomor pesanan Storing tidak valid.".to_string())
    }
}

fn resolve_allowed_save_path(requested_path: &str, slots: &[SaveSlotInfo]) -> Result<PathBuf, String> {
    if slots.is_empty() {
        return Err(
            "Belum ada data simpanan game yang ditemukan. Lakukan Simpan Cepat (Quick Save) di game terlebih dahulu."
                .to_string(),
        );
    }
    let req = requested_path.trim();
    if req.is_empty() {
        return Ok(PathBuf::from(&slots[0].path));
    }
    // Strictly allow only save slots discovered inside ETS2/ATS profile folders
    for slot in slots {
        if slot.path.eq_ignore_ascii_case(req) {
            return Ok(PathBuf::from(&slot.path));
        }
    }
    Err("Slot simpanan yang dipilih tidak ditemukan. Tekan Muat Ulang lalu pilih kembali.".to_string())
}

fn handle_command(cmd: StoringCommand) {
    let action = cmd.action.trim().to_ascii_lowercase();
    if action.is_empty() {
        return;
    }

    let (game_digit, profile_hint) = {
        let guard = state_store().lock().unwrap_or_else(|e| e.into_inner());
        let g = if !cmd.game_id.trim().is_empty() {
            normalize_game_digit(&cmd.game_id).to_string()
        } else if !guard.game_id.is_empty() {
            guard.game_id.clone()
        } else {
            "1".to_string()
        };
        let p = if !cmd.active_profile_dir.trim().is_empty() {
            cmd.active_profile_dir.trim().to_string()
        } else {
            guard.active_profile_dir.clone()
        };
        (g, p)
    };

    set_busy(true);

    match action.as_str() {
        "refresh" => match refresh_board_and_saves(&game_digit, &profile_hint) {
            Ok(_) => set_action_result(cmd.seq, &action, true, String::new(), None),
            Err(e) => set_action_result(cmd.seq, &action, false, e, None),
        },

        "claim" => {
            let oid = match validate_safe_order_id(&cmd.order_id) {
                Ok(id) => id,
                Err(e) => {
                    set_action_result(cmd.seq, &action, false, e, None);
                    return;
                }
            };
            let ep = format!("/api/tracker/storing/orders/{}/claim", oid);
            match call_storing_api("POST", &ep, Some(json!({})), &game_digit) {
                Ok(resp) => {
                    let msg = resp
                        .get("message")
                        .and_then(|v| v.as_str())
                        .unwrap_or("Tugas Storing berhasil diambil.")
                        .to_string();
                    let _ = refresh_board_and_saves(&game_digit, &profile_hint);
                    set_action_result(cmd.seq, &action, true, msg, None);
                }
                Err(e) => {
                    let _ = refresh_board_and_saves(&game_digit, &profile_hint);
                    set_action_result(cmd.seq, &action, false, e, None);
                }
            }
        }

        "dispatch_save" => {
            // Always verify against latest server-validated active SPK before modifying any save
            let board = match refresh_board_and_saves(&game_digit, &profile_hint) {
                Ok(b) => b,
                Err(e) => {
                    set_action_result(cmd.seq, &action, false, e, None);
                    return;
                }
            };
            let active = match board.get("activeOrder").and_then(|v| v.as_object()) {
                Some(a) => a,
                None => {
                    set_action_result(
                        cmd.seq,
                        &action,
                        false,
                        "Tidak ada tugas Storing aktif yang sedang Anda kerjakan.".to_string(),
                        None,
                    );
                    return;
                }
            };

            let active_id = active.get("id").and_then(|v| v.as_str()).unwrap_or("");
            if !cmd.order_id.trim().is_empty() && cmd.order_id.trim() != active_id {
                set_action_result(
                    cmd.seq,
                    &action,
                    false,
                    "Pesanan aktif sudah berubah. Silakan muat ulang daftar tugas.".to_string(),
                    None,
                );
                return;
            }

            let order_game = active.get("gameId").and_then(|v| v.as_str()).unwrap_or("1");
            if normalize_game_digit(order_game) != game_digit {
                set_action_result(
                    cmd.seq,
                    &action,
                    false,
                    format!(
                        "Pesanan ini khusus untuk {}, bukan game yang sedang Anda buka.",
                        if order_game == "2" { "ATS" } else { "ETS2" }
                    ),
                    None,
                );
                return;
            }

            let from_id = active
                .get("dispatchFromInGameId")
                .and_then(|v| v.as_str())
                .filter(|s| !s.trim().is_empty())
                .or_else(|| active.get("dispatchFromCity").and_then(|v| v.as_str()))
                .unwrap_or("");
            let to_id = active
                .get("dispatchToInGameId")
                .and_then(|v| v.as_str())
                .filter(|s| !s.trim().is_empty())
                .or_else(|| active.get("dispatchToCity").and_then(|v| v.as_str()))
                .unwrap_or("");
            let dist_km = active
                .get("estimatedDistanceKm")
                .and_then(|v| v.as_u64())
                .unwrap_or(200) as u32;
            let service_mode = active
                .get("serviceMode")
                .and_then(|v| v.as_str())
                .unwrap_or("storing_parts");
            let spk_number = active
                .get("spkNumber")
                .and_then(|v| v.as_str())
                .unwrap_or("SPK");

            let slots = {
                let guard = state_store().lock().unwrap_or_else(|e| e.into_inner());
                guard.save_slots.clone()
            };
            let save_path = match resolve_allowed_save_path(&cmd.save_path, &slots) {
                Ok(p) => p,
                Err(e) => {
                    set_action_result(cmd.seq, &action, false, e, None);
                    return;
                }
            };

            let market_mode = if cmd.market_mode.eq_ignore_ascii_case("cargo_market") {
                "cargo_market"
            } else {
                "freight_market"
            };

            match sii_dispatcher::inject_storing_job_into_save(
                &save_path,
                from_id,
                to_id,
                dist_km,
                service_mode,
                market_mode,
                spk_number,
                None,
            ) {
                Ok(res) => {
                    crate::companion_log(
                        "INFO ",
                        &format!(
                            "[STORING] Dispatched {} ({} -> {}, mode={}, comp={} -> {})",
                            spk_number,
                            res.source_city,
                            res.target_city,
                            res.market_mode,
                            res.source_company,
                            res.target_company
                        ),
                    );
                    // Refresh save slot metadata so `hasBackup` flips to true immediately
                    let updated_slots = sii_dispatcher::discover_save_slots(
                        &game_digit,
                        if profile_hint.is_empty() { None } else { Some(profile_hint.as_str()) },
                    );
                    {
                        let mut guard = state_store().lock().unwrap_or_else(|e| e.into_inner());
                        guard.save_slots = updated_slots;
                    }
                    let market_label = if res.market_mode == "cargo_market" {
                        "Pasar Muatan (Trailer Sendiri)"
                    } else {
                        "Pasar Angkutan (Freight Market)"
                    };
                    let msg = format!(
                        "Pekerjaan berhasil dipasang di simpanan Anda. Muat ulang simpanan tersebut di game, lalu ambil di {} perusahaan {} ({}).",
                        market_label,
                        res.source_company.to_uppercase(),
                        res.source_city
                    );
                    set_action_result(cmd.seq, &action, true, msg, Some(res));
                }
                Err(e) => {
                    crate::companion_log("WARN ", &format!("[STORING] Dispatch failed: {}", e));
                    set_action_result(cmd.seq, &action, false, e, None);
                }
            }
        }

        "restore_backup" => {
            let slots = sii_dispatcher::discover_save_slots(
                &game_digit,
                if profile_hint.is_empty() { None } else { Some(profile_hint.as_str()) },
            );
            let save_path = match resolve_allowed_save_path(&cmd.save_path, &slots) {
                Ok(p) => p,
                Err(e) => {
                    set_action_result(cmd.seq, &action, false, e, None);
                    return;
                }
            };
            match sii_dispatcher::restore_save_backup(&save_path) {
                Ok(msg) => {
                    crate::companion_log("INFO ", "[STORING] Save backup restored cleanly.");
                    set_action_result(cmd.seq, &action, true, msg, None);
                }
                Err(e) => set_action_result(cmd.seq, &action, false, e, None),
            }
        }

        "link_job" => {
            let oid = match validate_safe_order_id(&cmd.order_id) {
                Ok(id) => id,
                Err(e) => {
                    set_action_result(cmd.seq, &action, false, e, None);
                    return;
                }
            };
            let job_id = if !cmd.job_id.trim().is_empty() {
                cmd.job_id.trim().to_string()
            } else if !cmd.active_job_id.trim().is_empty() {
                cmd.active_job_id.trim().to_string()
            } else {
                let guard = state_store().lock().unwrap_or_else(|e| e.into_inner());
                guard
                    .board_data
                    .get("matchingJob")
                    .and_then(|m| m.get("jobId"))
                    .and_then(|v| v.as_str())
                    .unwrap_or("")
                    .to_string()
            };
            if job_id.is_empty() {
                set_action_result(
                    cmd.seq,
                    &action,
                    false,
                    "Belum ada perjalanan aktif yang terdeteksi. Ambil pekerjaan di game lalu tekan Muat Ulang.".to_string(),
                    None,
                );
                return;
            }
            let ep = format!("/api/tracker/storing/orders/{}/link-job", oid);
            match call_storing_api("POST", &ep, Some(json!({ "jobId": job_id })), &game_digit) {
                Ok(resp) => {
                    let msg = resp
                        .get("message")
                        .and_then(|v| v.as_str())
                        .unwrap_or("Perjalanan berhasil ditautkan.")
                        .to_string();
                    let _ = refresh_board_and_saves(&game_digit, &profile_hint);
                    set_action_result(cmd.seq, &action, true, msg, None);
                }
                Err(e) => set_action_result(cmd.seq, &action, false, e, None),
            }
        }

        "send_note" => {
            let oid = match validate_safe_order_id(&cmd.order_id) {
                Ok(id) => id,
                Err(e) => {
                    set_action_result(cmd.seq, &action, false, e, None);
                    return;
                }
            };
            let ep = format!("/api/tracker/storing/orders/{}/note", oid);
            let body = json!({
                "message": cmd.message.trim(),
                "currentCity": cmd.current_city.trim(),
            });
            match call_storing_api("POST", &ep, Some(body), &game_digit) {
                Ok(resp) => {
                    let msg = resp
                        .get("message")
                        .and_then(|v| v.as_str())
                        .unwrap_or("Catatan perjalanan terkirim.")
                        .to_string();
                    let _ = refresh_board_and_saves(&game_digit, &profile_hint);
                    set_action_result(cmd.seq, &action, true, msg, None);
                }
                Err(e) => set_action_result(cmd.seq, &action, false, e, None),
            }
        }

        "confirm_arrival" => {
            let oid = match validate_safe_order_id(&cmd.order_id) {
                Ok(id) => id,
                Err(e) => {
                    set_action_result(cmd.seq, &action, false, e, None);
                    return;
                }
            };
            let ep = format!("/api/tracker/storing/orders/{}/confirm-arrival", oid);
            match call_storing_api("POST", &ep, Some(json!({})), &game_digit) {
                Ok(resp) => {
                    let msg = resp
                        .get("message")
                        .and_then(|v| v.as_str())
                        .unwrap_or("Kedatangan terkonfirmasi dan upah telah dicairkan.")
                        .to_string();
                    let _ = refresh_board_and_saves(&game_digit, &profile_hint);
                    set_action_result(cmd.seq, &action, true, msg, None);
                }
                Err(e) => {
                    let _ = refresh_board_and_saves(&game_digit, &profile_hint);
                    set_action_result(cmd.seq, &action, false, e, None);
                }
            }
        }

        "start_service" => {
            let oid = match validate_safe_order_id(&cmd.order_id) {
                Ok(id) => id,
                Err(e) => {
                    set_action_result(cmd.seq, &action, false, e, None);
                    return;
                }
            };
            let ep = format!("/api/tracker/storing/orders/{}/start-service", oid);
            match call_storing_api("POST", &ep, Some(json!({})), &game_digit) {
                Ok(resp) => {
                    let msg = resp
                        .get("message")
                        .and_then(|v| v.as_str())
                        .unwrap_or("Pengerjaan servis armada telah dimulai.")
                        .to_string();
                    let _ = refresh_board_and_saves(&game_digit, &profile_hint);
                    set_action_result(cmd.seq, &action, true, msg, None);
                }
                Err(e) => set_action_result(cmd.seq, &action, false, e, None),
            }
        }

        _ => {
            set_action_result(
                cmd.seq,
                &action,
                false,
                "Perintah tidak dikenali.".to_string(),
                None,
            );
        }
    }
}

fn command_loop() {
    let path = crate::get_companion_data_dir().join(COMMAND_FILE);
    let mut last_sig: Option<(u64, u64)> = None;
    let mut last_seq: u64 = 0;

    // Seed initial mtime so stale commands from a previous session are ignored on startup
    if let Ok(meta) = std::fs::metadata(&path) {
        let mtime = meta
            .modified()
            .ok()
            .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0);
        last_sig = Some((mtime, meta.len()));
    }

    loop {
        std::thread::sleep(Duration::from_millis(80));
        let meta = match std::fs::metadata(&path) {
            Ok(m) => m,
            Err(_) => continue,
        };
        let mtime = meta
            .modified()
            .ok()
            .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0);
        let sig = (mtime, meta.len());
        if last_sig == Some(sig) {
            continue;
        }
        last_sig = Some(sig);

        let text = match std::fs::read_to_string(&path) {
            Ok(t) => t,
            Err(_) => continue,
        };
        if let Ok(cmd) = serde_json::from_str::<StoringCommand>(&text) {
            if cmd.seq > 0 && cmd.seq == last_seq {
                continue;
            }
            if cmd.seq > 0 {
                last_seq = cmd.seq;
            }
            handle_command(cmd);
        }
    }
}

pub fn start_ipc_bridge() {
    static STARTED: OnceLock<()> = OnceLock::new();
    if STARTED.set(()).is_err() {
        return;
    }

    std::thread::Builder::new()
        .name("nismara-storing-ipc".into())
        .spawn(command_loop)
        .ok();
}
