//! Direct Client-to-Cloudflare-R2 Route Uploader (Zero Server Route Bandwidth).
//!
//! Workflow:
//! 1. `NismaraTracker.dll` or `job_sync.rs` strips `routePath` from `/api/tracker/jobs/sync-offline`
//!    (reducing server ingress payload from ~200-500 KB to ~2 KB) and writes
//!    `%LOCALAPPDATA%\Nismara Companion\data\pending_routes\<jobId>.nsmroute` once the server
//!    commits Stage-1 completion and returns `jobId`.
//! 2. This background worker compresses the route locally with `flate2` gzip (level 6),
//!    requests a short-lived (120s) Content-Length-locked AWS SigV4 Presigned PUT URL from
//!    `POST /api/tracker/jobs/<jobId>/route-upload-url`, PUTs the gzipped bytes straight to R2,
//!    and confirms via a tiny `POST /api/tracker/jobs/<jobId>/route-uploaded` call.
//! 3. Survives immediate game exit because Nismara Companion keeps running in System Tray.

use std::collections::HashMap;
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::OnceLock;
use std::time::{Duration, Instant};

use flate2::Compression;
use flate2::read::GzDecoder;
use flate2::write::GzEncoder;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

use crate::security;

const PENDING_ROUTES_DIR: &str = "pending_routes";
const PENDING_SNAPSHOTS_DIR: &str = "pending_snapshots";
const JOBS_DIR: &str = "jobs";
const MAX_ROUTE_POINTS: usize = 15_000;
const MAX_GZIP_BYTES: usize = 512 * 1024;
const MAX_RETRIES_PER_SESSION: u32 = 5;
const MAX_SNAPSHOT_RETRIES: u32 = 3;

#[derive(Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
struct PendingRouteFile {
    job_id: String,
    #[serde(default = "default_game_id")]
    game_id: String,
    #[serde(default)]
    points: Vec<Value>,
    #[serde(default)]
    draft_route_url: Option<String>,
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct PendingSnapshotFile {
    job_id: String,
    #[serde(default = "default_game_id")]
    game_id: String,
    #[serde(default)]
    snapshot: Value,
    #[serde(default)]
    points: Vec<Value>,
    #[serde(default)]
    draft_route_url: Option<String>,
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct HydrateDraftRequest {
    job_id: String,
    draft_route_url: String,
}

fn default_game_id() -> String {
    "1".to_string()
}

pub fn sanitize_job_id(raw: &str) -> String {
    raw.trim()
        .chars()
        .filter(|c| c.is_ascii_alphanumeric() || *c == '_' || *c == '-')
        .collect()
}

/// Normalizes incoming points (`{x, z, spd}` or `[x, z, spd]`) into compact `[x, z, spd]` tuples
/// matching `nismara-tracker-server/src/utils/r2RouteStorage.js` identically, stripping leading
/// stationary spawn teleports and full-route prefix replays.
pub fn normalize_route_points(raw_points: &[Value]) -> Vec<[f64; 3]> {
    let mut tuples: Vec<[f64; 3]> = Vec::with_capacity(raw_points.len().min(MAX_ROUTE_POINTS));

    for pt in raw_points {
        if tuples.len() >= MAX_ROUTE_POINTS {
            break;
        }
        let (rx, rz, rspd) = if let Some(arr) = pt.as_array() {
            if arr.len() < 2 {
                continue;
            }
            let x = arr[0].as_f64();
            let z = arr[1].as_f64();
            let s = arr.get(2).and_then(|v| v.as_f64()).unwrap_or(0.0);
            match (x, z) {
                (Some(x), Some(z)) => (x, z, s),
                _ => continue,
            }
        } else if let Some(obj) = pt.as_object() {
            let x = obj.get("x").and_then(|v| v.as_f64());
            let z = obj.get("z").and_then(|v| v.as_f64());
            let s = obj
                .get("spd")
                .or_else(|| obj.get("speed"))
                .and_then(|v| v.as_f64())
                .unwrap_or(0.0);
            match (x, z) {
                (Some(x), Some(z)) => (x, z, s),
                _ => continue,
            }
        } else {
            continue;
        };

        if !rx.is_finite() || !rz.is_finite() {
            continue;
        }
        let x = (rx * 10.0).round() / 10.0;
        let z = (rz * 10.0).round() / 10.0;
        let spd = if rspd.is_finite() {
            rspd.round().clamp(0.0, 400.0)
        } else {
            0.0
        };
        tuples.push([x, z, spd]);
    }

    // 1. Strip leading stationary spawn teleport(s) before truck begins driving
    let mut start_idx = 0usize;
    while tuples.len().saturating_sub(start_idx) >= 2 {
        let p0 = tuples[start_idx];
        let p1 = tuples[start_idx + 1];
        let dist = (p1[0] - p0[0]).hypot(p1[1] - p0[1]);
        if p0[2] <= 2.0 && p1[2] <= 2.0 && dist > 1500.0 {
            start_idx += 1;
        } else {
            break;
        }
    }
    let mut cleaned = if start_idx > 0 {
        tuples[start_idx..].to_vec()
    } else {
        tuples
    };

    // 2. Strip full-route prefix replays (`[A..M, A..Z]`)
    if cleaned.len() >= 4 {
        let s0 = cleaned[0];
        let s1 = cleaned[1];
        let mut splits = vec![0usize];
        for i in 2..cleaned.len() {
            let prev = cleaned[i - 1];
            let cur = cleaned[i];
            if (cur[0] - prev[0]).hypot(cur[1] - prev[1]) <= 1000.0 {
                continue;
            }
            let match0 = (cur[0] - s0[0]).hypot(cur[1] - s0[1]) <= 50.0;
            let match1 = if i + 1 < cleaned.len() {
                (cleaned[i + 1][0] - s1[0]).hypot(cleaned[i + 1][1] - s1[1]) <= 50.0
            } else {
                false
            };
            if match0 && match1 {
                splits.push(i);
            }
        }
        if splits.len() > 1 {
            let mut best: &[[f64; 3]] = &[];
            for k in 0..splits.len() {
                let from = splits[k];
                let to = if k + 1 < splits.len() {
                    splits[k + 1]
                } else {
                    cleaned.len()
                };
                let seg = &cleaned[from..to];
                if seg.len() >= best.len() {
                    best = seg;
                }
            }
            cleaned = best.to_vec();
        }
    }

    cleaned
}

/// Merges Session 1 (draft/cloud) route tuples with Session 2 (local) route tuples
/// without duplicating the seam point or creating finish->start loops.
pub fn merge_route_points(session1: &[[f64; 3]], session2: &[[f64; 3]]) -> Vec<[f64; 3]> {
    if session1.is_empty() {
        return if session2.len() > MAX_ROUTE_POINTS {
            session2[session2.len() - MAX_ROUTE_POINTS..].to_vec()
        } else {
            session2.to_vec()
        };
    }
    if session2.is_empty() {
        return if session1.len() > MAX_ROUTE_POINTS {
            session1[session1.len() - MAX_ROUTE_POINTS..].to_vec()
        } else {
            session1.to_vec()
        };
    }

    // If session2 already starts at the same origin prefix as session1, avoid duplicating full route
    if session1.len() >= 2 && session2.len() >= 2 {
        let m0 = (session2[0][0] - session1[0][0]).hypot(session2[0][1] - session1[0][1]) <= 50.0;
        let m1 = (session2[1][0] - session1[1][0]).hypot(session2[1][1] - session1[1][1]) <= 50.0;
        if m0 && m1 {
            let chosen = if session2.len() >= session1.len() {
                session2
            } else {
                session1
            };
            return if chosen.len() > MAX_ROUTE_POINTS {
                chosen[chosen.len() - MAX_ROUTE_POINTS..].to_vec()
            } else {
                chosen.to_vec()
            };
        }
    }

    let mut combined: Vec<[f64; 3]> = Vec::with_capacity((session1.len() + session2.len()).min(MAX_ROUTE_POINTS + 16));
    combined.extend_from_slice(session1);
    for &pt in session2 {
        if let Some(prev) = combined.last() {
            if (prev[0] - pt[0]).abs() < 0.05 && (prev[1] - pt[1]).abs() < 0.05 {
                continue;
            }
        }
        combined.push(pt);
    }
    if combined.len() > MAX_ROUTE_POINTS {
        combined = combined[combined.len() - MAX_ROUTE_POINTS..].to_vec();
    }
    combined
}

/// Decodes a gzipped or plain JSON route file from R2 (`{"v":1,"points":[[x,z,spd],...]}`).
pub fn decode_route_bytes(raw: &[u8]) -> Result<Vec<[f64; 3]>, String> {
    if raw.is_empty() {
        return Ok(Vec::new());
    }
    let json_text = if raw.len() >= 2 && raw[0] == 0x1f && raw[1] == 0x8b {
        let mut dec = GzDecoder::new(raw);
        let mut plain = String::new();
        dec.read_to_string(&mut plain)
            .map_err(|e| format!("gzip decode failed: {e}"))?;
        plain
    } else {
        String::from_utf8(raw.to_vec()).map_err(|e| format!("utf8 decode failed: {e}"))?
    };

    let val: Value = serde_json::from_str(&json_text).map_err(|e| format!("json parse failed: {e}"))?;
    let pts = val
        .get("points")
        .and_then(|v| v.as_array())
        .map(|arr| normalize_route_points(arr))
        .unwrap_or_default();
    Ok(pts)
}

/// Encodes already-normalized `[x, z, spd]` tuples into the exact gzipped JSON schema for R2.
pub fn encode_tuples_gzip(job_id: &str, game_id: &str, tuples: &[[f64; 3]]) -> Result<(Vec<u8>, usize), String> {
    let safe_id = sanitize_job_id(job_id);
    if safe_id.is_empty() {
        return Err("Invalid jobId".to_string());
    }
    if tuples.is_empty() {
        return Err("Empty route".to_string());
    }
    let count = tuples.len().min(MAX_ROUTE_POINTS);
    let slice = &tuples[tuples.len() - count..];
    let doc = json!({
        "v": 1,
        "jobId": safe_id,
        "gameId": if game_id == "2" { "2" } else { "1" },
        "points": slice,
    });
    let json_bytes = serde_json::to_vec(&doc).map_err(|e| format!("JSON serialize failed: {e}"))?;

    let mut encoder = GzEncoder::new(Vec::new(), Compression::new(6));
    encoder
        .write_all(&json_bytes)
        .map_err(|e| format!("Gzip write failed: {e}"))?;
    let gzip_bytes = encoder
        .finish()
        .map_err(|e| format!("Gzip finish failed: {e}"))?;

    if gzip_bytes.len() > MAX_GZIP_BYTES {
        return Err(format!(
            "Compressed route exceeds 512 KB limit ({} bytes)",
            gzip_bytes.len()
        ));
    }
    Ok((gzip_bytes, count))
}

/// Encodes route points into the exact gzipped JSON schema expected by `routes.nismara.web.id`:
/// `{ "v": 1, "jobId": "...", "gameId": "1"|"2", "points": [[x, z, spd], ...] }`
pub fn encode_route_gzip(job_id: &str, game_id: &str, raw_points: &[Value]) -> Result<(Vec<u8>, usize), String> {
    let tuples = normalize_route_points(raw_points);
    encode_tuples_gzip(job_id, game_id, &tuples)
}

/// Atomically writes a pending direct-R2 route upload task into `data/pending_routes/<jobId>.nsmroute`.
pub fn enqueue_pending_route_file(
    data_dir: &Path,
    job_id: &str,
    game_id: &str,
    points: &[Value],
    draft_route_url: Option<&str>,
) -> bool {
    let safe_id = sanitize_job_id(job_id);
    let clean_draft = draft_route_url.map(|s| s.trim()).filter(|s| !s.is_empty());
    if safe_id.is_empty() || (points.is_empty() && clean_draft.is_none()) {
        return false;
    }
    let dir = data_dir.join(PENDING_ROUTES_DIR);
    if fs::create_dir_all(&dir).is_err() {
        return false;
    }
    let mut payload = json!({
        "jobId": safe_id,
        "gameId": if game_id == "2" { "2" } else { "1" },
        "points": points,
    });
    if let Some(url) = clean_draft {
        if let Some(obj) = payload.as_object_mut() {
            obj.insert("draftRouteUrl".to_string(), Value::String(url.to_string()));
        }
    }
    let target = dir.join(format!("{safe_id}.nsmroute"));
    let tmp = dir.join(format!("{safe_id}.nsmroute.tmp"));
    if fs::write(&tmp, payload.to_string()).is_ok() && fs::rename(&tmp, &target).is_ok() {
        return true;
    }
    let _ = fs::remove_file(&tmp);
    false
}

fn split_https_url(full_url: &str) -> Result<(bool, String, u16, String), String> {
    let trimmed = full_url.trim();
    let (is_https, rest) = if let Some(r) = trimmed.strip_prefix("https://") {
        (true, r)
    } else if let Some(r) = trimmed.strip_prefix("http://") {
        (false, r)
    } else {
        return Err("Invalid presigned URL scheme".to_string());
    };
    let (authority, path_and_query) = match rest.find('/') {
        Some(idx) => (&rest[..idx], &rest[idx..]),
        None => (rest, "/"),
    };
    let (host, port) = match authority.rsplit_once(':') {
        Some((h, p)) => (
            h.to_string(),
            p.parse::<u16>().unwrap_or(if is_https { 443 } else { 80 }),
        ),
        None => (authority.to_string(), if is_https { 443 } else { 80 }),
    };
    Ok((is_https, host, port, path_and_query.to_string()))
}

#[cfg(target_os = "windows")]
fn perform_raw_put(
    full_url: &str,
    headers: &[(String, String)],
    body_bytes: &[u8],
) -> Result<u16, String> {
    use std::ptr;

    type HINTERNET = *mut core::ffi::c_void;
    const WINHTTP_ACCESS_TYPE_DEFAULT_PROXY: u32 = 0;
    const WINHTTP_FLAG_SECURE: u32 = 0x00800000;
    const WINHTTP_QUERY_STATUS_CODE: u32 = 19;
    const WINHTTP_QUERY_FLAG_NUMBER: u32 = 0x20000000;

    #[link(name = "winhttp")]
    unsafe extern "system" {
        fn WinHttpOpen(
            pszAgentW: *const u16,
            dwAccessType: u32,
            pszProxyW: *const u16,
            pszProxyBypassW: *const u16,
            dwFlags: u32,
        ) -> HINTERNET;
        fn WinHttpSetTimeouts(
            hInternet: HINTERNET,
            nResolveTimeout: i32,
            nConnectTimeout: i32,
            nSendTimeout: i32,
            nReceiveTimeout: i32,
        ) -> i32;
        fn WinHttpConnect(
            hSession: HINTERNET,
            pswzServerName: *const u16,
            nServerPort: u16,
            dwReserved: u32,
        ) -> HINTERNET;
        fn WinHttpOpenRequest(
            hConnect: HINTERNET,
            pwszVerb: *const u16,
            pwszObjectName: *const u16,
            pwszVersion: *const u16,
            pwszReferrer: *const u16,
            ppwszAcceptTypes: *const *const u16,
            dwFlags: u32,
        ) -> HINTERNET;
        fn WinHttpSendRequest(
            hRequest: HINTERNET,
            lpszHeaders: *const u16,
            dwHeadersLength: u32,
            lpOptional: *mut core::ffi::c_void,
            dwOptionalLength: u32,
            dwTotalLength: u32,
            dwContext: usize,
        ) -> i32;
        fn WinHttpReceiveResponse(hRequest: HINTERNET, lpReserved: *mut core::ffi::c_void) -> i32;
        fn WinHttpQueryHeaders(
            hRequest: HINTERNET,
            dwInfoLevel: u32,
            pwszName: *const u16,
            lpBuffer: *mut core::ffi::c_void,
            lpdwBufferLength: *mut u32,
            lpdwIndex: *mut u32,
        ) -> i32;
        fn WinHttpCloseHandle(hInternet: HINTERNET) -> i32;
    }

    let (is_https, host, port, path_and_query) = split_https_url(full_url)?;
    let to_wide = |s: &str| -> Vec<u16> { s.encode_utf16().chain(std::iter::once(0)).collect() };

    let mut headers_str = String::new();
    for (k, v) in headers {
        // WinHttpSendRequest emits Content-Length automatically from dwTotalLength; skip duplicate
        if k.eq_ignore_ascii_case("content-length") {
            continue;
        }
        headers_str.push_str(&format!("{k}: {v}\r\n"));
    }

    let agent_w = to_wide("NismaraCompanion-R2/1.0");
    let host_w = to_wide(&host);
    let method_w = to_wide("PUT");
    let path_w = to_wide(&path_and_query);
    let headers_w: Vec<u16> = headers_str.encode_utf16().collect();

    unsafe {
        let h_session = WinHttpOpen(
            agent_w.as_ptr(),
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            ptr::null(),
            ptr::null(),
            0,
        );
        if h_session.is_null() {
            return Err("WinHttpOpen failed".to_string());
        }
        WinHttpSetTimeouts(h_session, 5000, 5000, 15000, 15000);

        let h_connect = WinHttpConnect(h_session, host_w.as_ptr(), port, 0);
        if h_connect.is_null() {
            WinHttpCloseHandle(h_session);
            return Err("WinHttpConnect failed for R2".to_string());
        }

        let flags = if is_https { WINHTTP_FLAG_SECURE } else { 0 };
        let h_request = WinHttpOpenRequest(
            h_connect,
            method_w.as_ptr(),
            path_w.as_ptr(),
            ptr::null(),
            ptr::null(),
            ptr::null(),
            flags,
        );
        if h_request.is_null() {
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            return Err("WinHttpOpenRequest failed for R2".to_string());
        }

        let sent = WinHttpSendRequest(
            h_request,
            headers_w.as_ptr(),
            headers_w.len() as u32,
            body_bytes.as_ptr() as *mut core::ffi::c_void,
            body_bytes.len() as u32,
            body_bytes.len() as u32,
            0,
        );
        if sent == 0 || WinHttpReceiveResponse(h_request, ptr::null_mut()) == 0 {
            WinHttpCloseHandle(h_request);
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            return Err("R2 PUT request failed".to_string());
        }

        let mut status_code: u32 = 0;
        let mut status_size: u32 = std::mem::size_of::<u32>() as u32;
        WinHttpQueryHeaders(
            h_request,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            ptr::null(),
            (&mut status_code as *mut u32) as *mut core::ffi::c_void,
            &mut status_size,
            ptr::null_mut(),
        );

        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
        Ok(status_code as u16)
    }
}

#[cfg(target_os = "windows")]
fn perform_raw_get(full_url: &str) -> Result<(u16, Vec<u8>), String> {
    use std::ptr;

    type HINTERNET = *mut core::ffi::c_void;
    const WINHTTP_ACCESS_TYPE_DEFAULT_PROXY: u32 = 0;
    const WINHTTP_FLAG_SECURE: u32 = 0x00800000;
    const WINHTTP_QUERY_STATUS_CODE: u32 = 19;
    const WINHTTP_QUERY_FLAG_NUMBER: u32 = 0x20000000;

    #[link(name = "winhttp")]
    unsafe extern "system" {
        fn WinHttpOpen(
            pszAgentW: *const u16,
            dwAccessType: u32,
            pszProxyW: *const u16,
            pszProxyBypassW: *const u16,
            dwFlags: u32,
        ) -> HINTERNET;
        fn WinHttpSetTimeouts(
            hInternet: HINTERNET,
            nResolveTimeout: i32,
            nConnectTimeout: i32,
            nSendTimeout: i32,
            nReceiveTimeout: i32,
        ) -> i32;
        fn WinHttpConnect(
            hSession: HINTERNET,
            pswzServerName: *const u16,
            nServerPort: u16,
            dwReserved: u32,
        ) -> HINTERNET;
        fn WinHttpOpenRequest(
            hConnect: HINTERNET,
            pwszVerb: *const u16,
            pwszObjectName: *const u16,
            pwszVersion: *const u16,
            pwszReferrer: *const u16,
            ppwszAcceptTypes: *const *const u16,
            dwFlags: u32,
        ) -> HINTERNET;
        fn WinHttpSendRequest(
            hRequest: HINTERNET,
            lpszHeaders: *const u16,
            dwHeadersLength: u32,
            lpOptional: *mut core::ffi::c_void,
            dwOptionalLength: u32,
            dwTotalLength: u32,
            dwContext: usize,
        ) -> i32;
        fn WinHttpReceiveResponse(hRequest: HINTERNET, lpReserved: *mut core::ffi::c_void) -> i32;
        fn WinHttpQueryHeaders(
            hRequest: HINTERNET,
            dwInfoLevel: u32,
            pwszName: *const u16,
            lpBuffer: *mut core::ffi::c_void,
            lpdwBufferLength: *mut u32,
            lpdwIndex: *mut u32,
        ) -> i32;
        fn WinHttpQueryDataAvailable(hRequest: HINTERNET, lpdwNumberOfBytesAvailable: *mut u32) -> i32;
        fn WinHttpReadData(
            hRequest: HINTERNET,
            lpBuffer: *mut core::ffi::c_void,
            dwNumberOfBytesToRead: u32,
            lpdwNumberOfBytesRead: *mut u32,
        ) -> i32;
        fn WinHttpCloseHandle(hInternet: HINTERNET) -> i32;
    }

    let (is_https, host, port, path_and_query) = split_https_url(full_url)?;
    let to_wide = |s: &str| -> Vec<u16> { s.encode_utf16().chain(std::iter::once(0)).collect() };

    let agent_w = to_wide("NismaraCompanion-R2/1.0");
    let host_w = to_wide(&host);
    let method_w = to_wide("GET");
    let path_w = to_wide(&path_and_query);
    let headers_w: Vec<u16> = "Accept-Encoding: gzip\r\nCache-Control: no-cache\r\n"
        .encode_utf16()
        .collect();

    unsafe {
        let h_session = WinHttpOpen(
            agent_w.as_ptr(),
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            ptr::null(),
            ptr::null(),
            0,
        );
        if h_session.is_null() {
            return Err("WinHttpOpen failed".to_string());
        }
        WinHttpSetTimeouts(h_session, 5000, 5000, 10000, 15000);

        let h_connect = WinHttpConnect(h_session, host_w.as_ptr(), port, 0);
        if h_connect.is_null() {
            WinHttpCloseHandle(h_session);
            return Err("WinHttpConnect failed for R2 GET".to_string());
        }

        let flags = if is_https { WINHTTP_FLAG_SECURE } else { 0 };
        let h_request = WinHttpOpenRequest(
            h_connect,
            method_w.as_ptr(),
            path_w.as_ptr(),
            ptr::null(),
            ptr::null(),
            ptr::null(),
            flags,
        );
        if h_request.is_null() {
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            return Err("WinHttpOpenRequest failed for R2 GET".to_string());
        }

        let sent = WinHttpSendRequest(
            h_request,
            headers_w.as_ptr(),
            headers_w.len() as u32,
            ptr::null_mut(),
            0,
            0,
            0,
        );
        if sent == 0 || WinHttpReceiveResponse(h_request, ptr::null_mut()) == 0 {
            WinHttpCloseHandle(h_request);
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            return Err("R2 GET request failed".to_string());
        }

        let mut status_code: u32 = 0;
        let mut status_size: u32 = std::mem::size_of::<u32>() as u32;
        WinHttpQueryHeaders(
            h_request,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            ptr::null(),
            (&mut status_code as *mut u32) as *mut core::ffi::c_void,
            &mut status_size,
            ptr::null_mut(),
        );

        let mut body: Vec<u8> = Vec::new();
        if status_code == 200 {
            loop {
                let mut avail: u32 = 0;
                if WinHttpQueryDataAvailable(h_request, &mut avail) == 0 || avail == 0 {
                    break;
                }
                if body.len() + avail as usize > 4 * 1024 * 1024 {
                    break;
                }
                let mut chunk = vec![0u8; avail as usize];
                let mut read_bytes: u32 = 0;
                if WinHttpReadData(
                    h_request,
                    chunk.as_mut_ptr() as *mut core::ffi::c_void,
                    avail,
                    &mut read_bytes,
                ) == 0
                    || read_bytes == 0
                {
                    break;
                }
                body.extend_from_slice(&chunk[..read_bytes as usize]);
            }
        }

        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
        Ok((status_code as u16, body))
    }
}

#[cfg(not(target_os = "windows"))]
fn perform_raw_get(full_url: &str) -> Result<(u16, Vec<u8>), String> {
    use std::process::Command;

    let output = Command::new("curl")
        .arg("-sS")
        .arg("--max-time")
        .arg("15")
        .arg("-H")
        .arg("Cache-Control: no-cache")
        .arg("-w")
        .arg("\n%{http_code}")
        .arg(full_url)
        .output()
        .map_err(|e| format!("curl GET failed: {e}"))?;

    let stdout = output.stdout;
    if let Some(pos) = stdout.iter().rposition(|&b| b == b'\n') {
        let code_str = String::from_utf8_lossy(&stdout[pos + 1..]);
        let code = code_str.trim().parse::<u16>().unwrap_or(0);
        return Ok((code, stdout[..pos].to_vec()));
    }
    Ok((0, Vec::new()))
}

#[cfg(not(target_os = "windows"))]
fn perform_raw_put(
    full_url: &str,
    headers: &[(String, String)],
    body_bytes: &[u8],
) -> Result<u16, String> {
    use std::process::{Command, Stdio};

    let mut cmd = Command::new("curl");
    cmd.arg("-sS")
        .arg("-X")
        .arg("PUT")
        .arg("-o")
        .arg("/dev/null")
        .arg("-w")
        .arg("%{http_code}")
        .arg("--max-time")
        .arg("15");
    for (k, v) in headers {
        if k.eq_ignore_ascii_case("content-length") {
            continue;
        }
        cmd.arg("-H").arg(format!("{k}: {v}"));
    }
    cmd.arg("--data-binary")
        .arg("@-")
        .arg(full_url)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());

    let mut child = cmd.spawn().map_err(|e| format!("curl spawn failed: {e}"))?;
    if let Some(mut stdin) = child.stdin.take() {
        stdin
            .write_all(body_bytes)
            .map_err(|e| format!("curl stdin write failed: {e}"))?;
    }
    let output = child
        .wait_with_output()
        .map_err(|e| format!("curl wait failed: {e}"))?;
    let code_str = String::from_utf8_lossy(&output.stdout);
    Ok(code_str.trim().parse::<u16>().unwrap_or(0))
}

enum UploadOutcome {
    Done,
    DropFile,
    RetryLater(String),
}

fn is_allowed_draft_url(url: &str) -> bool {
    let trimmed = url.trim();
    trimmed.starts_with("https://") && trimmed.contains("/draft/")
}

fn load_cached_cloud_route_tuples(data_dir: &Path, safe_id: &str) -> Vec<[f64; 3]> {
    let cache_path = data_dir.join(JOBS_DIR).join(format!("cloud_route_{safe_id}.json"));
    let Ok(raw) = fs::read(&cache_path) else {
        return Vec::new();
    };
    decode_route_bytes(&raw).unwrap_or_default()
}

fn save_cached_cloud_route_tuples(data_dir: &Path, safe_id: &str, tuples: &[[f64; 3]]) {
    if tuples.is_empty() {
        return;
    }
    let dir = data_dir.join(JOBS_DIR);
    if fs::create_dir_all(&dir).is_err() {
        return;
    }
    let doc = json!({
        "v": 1,
        "jobId": safe_id,
        "points": tuples,
    });
    let target = dir.join(format!("cloud_route_{safe_id}.json"));
    let tmp = dir.join(format!("cloud_route_{safe_id}.json.tmp"));
    if fs::write(&tmp, doc.to_string()).is_ok() {
        let _ = fs::rename(&tmp, &target);
    } else {
        let _ = fs::remove_file(&tmp);
    }
}

fn fetch_draft_route_tuples(data_dir: &Path, safe_id: &str, draft_url: &str) -> Vec<[f64; 3]> {
    let cached = load_cached_cloud_route_tuples(data_dir, safe_id);
    if !cached.is_empty() {
        return cached;
    }
    if !is_allowed_draft_url(draft_url) {
        return Vec::new();
    }
    match perform_raw_get(draft_url) {
        Ok((200, bytes)) => match decode_route_bytes(&bytes) {
            Ok(pts) if !pts.is_empty() => {
                save_cached_cloud_route_tuples(data_dir, safe_id, &pts);
                pts
            }
            _ => Vec::new(),
        },
        _ => Vec::new(),
    }
}

fn process_hydrate_request(data_dir: &Path, path: &Path) -> UploadOutcome {
    let raw_text = match fs::read_to_string(path) {
        Ok(t) => t,
        Err(_) => return UploadOutcome::DropFile,
    };
    let req: HydrateDraftRequest = match serde_json::from_str(&raw_text) {
        Ok(r) => r,
        Err(_) => return UploadOutcome::DropFile,
    };
    let safe_id = sanitize_job_id(&req.job_id);
    if safe_id.is_empty() || !is_allowed_draft_url(&req.draft_route_url) {
        return UploadOutcome::DropFile;
    }
    match perform_raw_get(&req.draft_route_url) {
        Ok((200, bytes)) => match decode_route_bytes(&bytes) {
            Ok(pts) => {
                save_cached_cloud_route_tuples(data_dir, &safe_id, &pts);
                crate::companion_log(
                    "INFO ",
                    &format!(
                        "[CLOUD RESUME] Hydrated {} Session-1 route points for Job #{} from R2 draft.",
                        pts.len(),
                        safe_id
                    ),
                );
                UploadOutcome::Done
            }
            Err(e) => {
                crate::companion_log(
                    "WARN ",
                    &format!("[CLOUD RESUME] Invalid draft route Job #{safe_id}: {e}"),
                );
                UploadOutcome::DropFile
            }
        },
        Ok((404, _)) => {
            crate::companion_log(
                "INFO ",
                &format!("[CLOUD RESUME] Draft route for Job #{safe_id} expired or missing on R2 (404)."),
            );
            UploadOutcome::DropFile
        }
        Ok((code, _)) => UploadOutcome::RetryLater(format!("draft GET HTTP {code}")),
        Err(e) => UploadOutcome::RetryLater(format!("draft GET error: {e}")),
    }
}

fn process_single_snapshot_file(data_dir: &Path, path: &Path, driver_token: &str) -> UploadOutcome {
    let raw_text = match fs::read_to_string(path) {
        Ok(t) => t,
        Err(_) => return UploadOutcome::DropFile,
    };
    let parsed: PendingSnapshotFile = match serde_json::from_str(&raw_text) {
        Ok(p) => p,
        Err(_) => return UploadOutcome::DropFile,
    };

    let safe_id = sanitize_job_id(&parsed.job_id);
    if safe_id.is_empty() {
        return UploadOutcome::DropFile;
    }

    // Merge any hydrated Session-1 draft route so PC #2's snapshot preserves full trajectory
    let local_tuples = normalize_route_points(&parsed.points);
    let session1_tuples = if let Some(ref draft_url) = parsed.draft_route_url {
        if !draft_url.trim().is_empty() {
            fetch_draft_route_tuples(data_dir, &safe_id, draft_url)
        } else {
            load_cached_cloud_route_tuples(data_dir, &safe_id)
        }
    } else {
        load_cached_cloud_route_tuples(data_dir, &safe_id)
    };
    let merged_tuples = merge_route_points(&session1_tuples, &local_tuples);

    let mut draft_route_uploaded = false;
    let mut draft_points_count: usize = 0;

    // Step 1: Direct PUT draft route to R2 (`draft/<jobId>`) if we have coordinates
    if !merged_tuples.is_empty() {
        if let Ok((gzip_bytes, pts_cnt)) = encode_tuples_gzip(&safe_id, &parsed.game_id, &merged_tuples) {
            let presign_ep = format!("/api/tracker/jobs/{safe_id}/draft-route-url");
            let presign_body = json!({
                "contentLength": gzip_bytes.len(),
                "pointsCount": pts_cnt,
            })
            .to_string();

            if let Ok(resp) = security::perform_signed_http(
                "POST",
                &presign_ep,
                Some(&presign_body),
                Some(driver_token),
                env!("CARGO_PKG_VERSION"),
                None,
            ) {
                if resp.status == 404 {
                    return UploadOutcome::DropFile;
                }
                if resp.status == 200 {
                    if let Ok(v) = serde_json::from_str::<Value>(&resp.body) {
                        if let Some(data) = v.get("data") {
                            if let Some(put_url) = data.get("putUrl").and_then(|u| u.as_str()) {
                                let mut headers: Vec<(String, String)> = Vec::new();
                                if let Some(hdrs) = data.get("headers").and_then(|h| h.as_object()) {
                                    for (k, hv) in hdrs {
                                        if let Some(vs) = hv.as_str() {
                                            headers.push((k.clone(), vs.to_string()));
                                        }
                                    }
                                }
                                match perform_raw_put(put_url, &headers, &gzip_bytes) {
                                    Ok(status) if status == 200 || status == 201 || status == 204 => {
                                        draft_route_uploaded = true;
                                        draft_points_count = pts_cnt;
                                    }
                                    Ok(status) => {
                                        crate::companion_log(
                                            "WARN ",
                                            &format!("[CLOUD SNAP] Draft R2 PUT HTTP {status} for Job #{safe_id}"),
                                        );
                                    }
                                    Err(e) => {
                                        crate::companion_log(
                                            "WARN ",
                                            &format!("[CLOUD SNAP] Draft R2 PUT error for Job #{safe_id}: {e}"),
                                        );
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Step 2: Send lightweight (~1 KB) metrics snapshot to server (`POST /jobs/:jobId/cloud-snapshot`)
    let mut snap_obj = match parsed.snapshot {
        Value::Object(map) => map,
        _ => serde_json::Map::new(),
    };
    snap_obj.remove("routePath");
    snap_obj.remove("newRoutePoints");
    snap_obj.insert("draftRouteUploaded".to_string(), Value::Bool(draft_route_uploaded));
    snap_obj.insert("draftRoutePointsCount".to_string(), json!(draft_points_count));
    let snap_body = Value::Object(snap_obj).to_string();

    let snap_ep = format!("/api/tracker/jobs/{safe_id}/cloud-snapshot");
    match security::perform_signed_http(
        "POST",
        &snap_ep,
        Some(&snap_body),
        Some(driver_token),
        env!("CARGO_PKG_VERSION"),
        None,
    ) {
        Ok(r) if r.status >= 200 && r.status < 300 => {
            crate::companion_log(
                "INFO ",
                &format!(
                    "[CLOUD SNAP] Synced Job #{safe_id} metadata + draft route ({} pts, r2={}).",
                    draft_points_count,
                    if draft_route_uploaded { "ok" } else { "skip" }
                ),
            );
            UploadOutcome::Done
        }
        Ok(r) if r.status == 404 || r.status == 400 => UploadOutcome::DropFile,
        Ok(r) => UploadOutcome::RetryLater(format!("cloud-snapshot HTTP {}", r.status)),
        Err(e) => UploadOutcome::RetryLater(format!("cloud-snapshot network error: {e}")),
    }
}

fn process_single_route_file(data_dir: &Path, path: &Path, driver_token: &str) -> UploadOutcome {
    let raw_text = match fs::read_to_string(path) {
        Ok(t) => t,
        Err(_) => return UploadOutcome::DropFile,
    };
    let parsed: PendingRouteFile = match serde_json::from_str(&raw_text) {
        Ok(p) => p,
        Err(_) => return UploadOutcome::DropFile,
    };

    let safe_id = sanitize_job_id(&parsed.job_id);
    if safe_id.is_empty() {
        return UploadOutcome::DropFile;
    }

    // Merge Session-1 draft route (hydrated cache or direct R2 fallback) with Session-2 points
    let local_tuples = normalize_route_points(&parsed.points);
    let session1_tuples = if let Some(ref draft_url) = parsed.draft_route_url {
        if !draft_url.trim().is_empty() {
            fetch_draft_route_tuples(data_dir, &safe_id, draft_url)
        } else {
            load_cached_cloud_route_tuples(data_dir, &safe_id)
        }
    } else {
        load_cached_cloud_route_tuples(data_dir, &safe_id)
    };
    let merged_tuples = merge_route_points(&session1_tuples, &local_tuples);
    if merged_tuples.is_empty() {
        return UploadOutcome::DropFile;
    }

    let (gzip_bytes, points_count) = match encode_tuples_gzip(&safe_id, &parsed.game_id, &merged_tuples) {
        Ok(v) => v,
        Err(e) => {
            crate::companion_log("WARN ", &format!("[ROUTE] Dropping invalid route Job #{safe_id}: {e}"));
            return UploadOutcome::DropFile;
        }
    };

    // Step 1: Request short-lived Content-Length-locked Presigned PUT URL from server
    let presign_ep = format!("/api/tracker/jobs/{safe_id}/route-upload-url");
    let presign_body = json!({
        "contentLength": gzip_bytes.len(),
        "pointsCount": points_count,
    })
    .to_string();

    let presign_resp = match security::perform_signed_http(
        "POST",
        &presign_ep,
        Some(&presign_body),
        Some(driver_token),
        env!("CARGO_PKG_VERSION"),
        None,
    ) {
        Ok(r) => r,
        Err(e) => return UploadOutcome::RetryLater(format!("presign network error: {e}")),
    };

    if presign_resp.status == 409 || presign_resp.status == 404 || presign_resp.status == 400 {
        // Already uploaded or job doesn't exist -> clean up local file
        return UploadOutcome::DropFile;
    }
    if presign_resp.status != 200 {
        return UploadOutcome::RetryLater(format!("presign HTTP {}", presign_resp.status));
    }

    let presign_json: Value = match serde_json::from_str(&presign_resp.body) {
        Ok(v) => v,
        Err(_) => return UploadOutcome::RetryLater("invalid presign JSON".to_string()),
    };
    let data = match presign_json.get("data") {
        Some(d) => d,
        None => return UploadOutcome::RetryLater("missing presign data".to_string()),
    };
    let put_url = match data.get("putUrl").and_then(|v| v.as_str()) {
        Some(u) if !u.is_empty() => u,
        _ => return UploadOutcome::RetryLater("missing putUrl".to_string()),
    };

    let mut headers: Vec<(String, String)> = Vec::new();
    if let Some(hdrs) = data.get("headers").and_then(|v| v.as_object()) {
        for (k, v) in hdrs {
            if let Some(vs) = v.as_str() {
                headers.push((k.clone(), vs.to_string()));
            }
        }
    }

    // Step 2: Direct PUT of gzipped route bytes straight to Cloudflare R2
    match perform_raw_put(put_url, &headers, &gzip_bytes) {
        Ok(status) if status == 200 || status == 201 || status == 204 => {}
        Ok(status) => {
            return UploadOutcome::RetryLater(format!("R2 PUT HTTP {status}"));
        }
        Err(e) => return UploadOutcome::RetryLater(format!("R2 PUT error: {e}")),
    }

    // Step 3: Confirm to server (~100 bytes) so `jobhistories.routePathUrl` is persisted
    let confirm_ep = format!("/api/tracker/jobs/{safe_id}/route-uploaded");
    let confirm_body = json!({ "pointsCount": points_count }).to_string();
    match security::perform_signed_http(
        "POST",
        &confirm_ep,
        Some(&confirm_body),
        Some(driver_token),
        env!("CARGO_PKG_VERSION"),
        None,
    ) {
        Ok(r) if r.status >= 200 && r.status < 300 => {
            let _ = fs::remove_file(data_dir.join(JOBS_DIR).join(format!("cloud_route_{safe_id}.json")));
            crate::companion_log(
                "INFO ",
                &format!(
                    "[ROUTE] Uploaded Job #{safe_id} directly to R2 ({points_count} pts, {:.1} KB gzip).",
                    gzip_bytes.len() as f64 / 1024.0
                ),
            );
            UploadOutcome::Done
        }
        Ok(r) => UploadOutcome::RetryLater(format!("confirm HTTP {}", r.status)),
        Err(e) => UploadOutcome::RetryLater(format!("confirm error: {e}")),
    }
}

fn worker_loop() {
    let mut retries: HashMap<PathBuf, (u32, Instant)> = HashMap::new();

    loop {
        std::thread::sleep(Duration::from_secs(2));

        let data_dir = crate::get_companion_data_dir();
        let routes_dir = data_dir.join(PENDING_ROUTES_DIR);
        let snapshots_dir = data_dir.join(PENDING_SNAPSHOTS_DIR);

        let mut hydrate_files: Vec<PathBuf> = Vec::new();
        let mut snap_files: Vec<PathBuf> = Vec::new();
        if let Ok(entries) = fs::read_dir(&snapshots_dir) {
            for e in entries.flatten() {
                let p = e.path();
                if !p.is_file() {
                    continue;
                }
                match p.extension().and_then(|ext| ext.to_str()) {
                    Some(ext) if ext.eq_ignore_ascii_case("req") => hydrate_files.push(p),
                    Some(ext) if ext.eq_ignore_ascii_case("nsmsnap") => snap_files.push(p),
                    _ => {}
                }
            }
        }

        let mut route_files: Vec<PathBuf> = Vec::new();
        if let Ok(entries) = fs::read_dir(&routes_dir) {
            for e in entries.flatten() {
                let p = e.path();
                if p.is_file()
                    && p.extension()
                        .and_then(|ext| ext.to_str())
                        .map(|ext| ext.eq_ignore_ascii_case("nsmroute"))
                        .unwrap_or(false)
                {
                    route_files.push(p);
                }
            }
        }

        if hydrate_files.is_empty() && snap_files.is_empty() && route_files.is_empty() {
            retries.clear();
            continue;
        }

        // 1. Process Draft Route Hydration requests (does not require driver token)
        hydrate_files.sort();
        for path in hydrate_files {
            if let Some((attempts, next_at)) = retries.get(&path) {
                if *attempts >= MAX_SNAPSHOT_RETRIES {
                    let _ = fs::remove_file(&path);
                    retries.remove(&path);
                    continue;
                }
                if Instant::now() < *next_at {
                    continue;
                }
            }
            match process_hydrate_request(&data_dir, &path) {
                UploadOutcome::Done | UploadOutcome::DropFile => {
                    let _ = fs::remove_file(&path);
                    retries.remove(&path);
                }
                UploadOutcome::RetryLater(reason) => {
                    let prev_attempts = retries.get(&path).map(|(a, _)| *a).unwrap_or(0);
                    let next_attempts = prev_attempts + 1;
                    let delay_sec = (5u64 * (1u64 << prev_attempts.min(3))).min(60);
                    crate::companion_log(
                        "WARN ",
                        &format!("[CLOUD RESUME] Hydrate retry {next_attempts}/{MAX_SNAPSHOT_RETRIES} in {delay_sec}s ({reason})"),
                    );
                    retries.insert(path, (next_attempts, Instant::now() + Duration::from_secs(delay_sec)));
                }
            }
        }

        if snap_files.is_empty() && route_files.is_empty() {
            continue;
        }

        let token = crate::resolve_driver_token_with_migration();
        if token.trim().is_empty() {
            continue;
        }

        // 2. Process 15-min & game-exit Cloud Snapshots (`*.nsmsnap`)
        snap_files.sort();
        for path in snap_files {
            if let Some((attempts, next_at)) = retries.get(&path) {
                if *attempts >= MAX_SNAPSHOT_RETRIES {
                    let _ = fs::remove_file(&path);
                    retries.remove(&path);
                    continue;
                }
                if Instant::now() < *next_at {
                    continue;
                }
            }
            match process_single_snapshot_file(&data_dir, &path, &token) {
                UploadOutcome::Done | UploadOutcome::DropFile => {
                    let _ = fs::remove_file(&path);
                    retries.remove(&path);
                }
                UploadOutcome::RetryLater(reason) => {
                    let prev_attempts = retries.get(&path).map(|(a, _)| *a).unwrap_or(0);
                    let next_attempts = prev_attempts + 1;
                    let delay_sec = (5u64 * (1u64 << prev_attempts.min(3))).min(60);
                    crate::companion_log(
                        "WARN ",
                        &format!("[CLOUD SNAP] Retry {next_attempts}/{MAX_SNAPSHOT_RETRIES} in {delay_sec}s ({reason})"),
                    );
                    retries.insert(path, (next_attempts, Instant::now() + Duration::from_secs(delay_sec)));
                }
            }
        }

        // 3. Process final direct-R2 job routes (`*.nsmroute`)
        route_files.sort();
        for path in route_files {
            if let Some((attempts, next_at)) = retries.get(&path) {
                if *attempts >= MAX_RETRIES_PER_SESSION {
                    let _ = fs::remove_file(&path);
                    retries.remove(&path);
                    continue;
                }
                if Instant::now() < *next_at {
                    continue;
                }
            }

            match process_single_route_file(&data_dir, &path, &token) {
                UploadOutcome::Done | UploadOutcome::DropFile => {
                    let _ = fs::remove_file(&path);
                    retries.remove(&path);
                }
                UploadOutcome::RetryLater(reason) => {
                    let prev_attempts = retries.get(&path).map(|(a, _)| *a).unwrap_or(0);
                    let next_attempts = prev_attempts + 1;
                    let delay_sec = (5u64 * (1u64 << prev_attempts.min(4))).min(120);
                    crate::companion_log(
                        "WARN ",
                        &format!(
                            "[ROUTE] Retry {next_attempts}/{MAX_RETRIES_PER_SESSION} in {delay_sec}s ({reason})"
                        ),
                    );
                    retries.insert(
                        path,
                        (next_attempts, Instant::now() + Duration::from_secs(delay_sec)),
                    );
                }
            }
        }
    }
}

pub fn start_background_worker() {
    static STARTED: OnceLock<()> = OnceLock::new();
    if STARTED.set(()).is_err() {
        return;
    }

    std::thread::Builder::new()
        .name("nismara-r2-route-upload".into())
        .spawn(worker_loop)
        .ok();
}

#[cfg(test)]
mod tests {
    use super::*;
    use flate2::read::GzDecoder;
    use std::io::Read;

    #[test]
    fn encode_route_gzip_matches_server_format_and_cleans_anomalies() {
        let raw = vec![
            // Leading stationary spawn teleport (> 1500m at <= 2 km/h) -> must be stripped
            json!({"x": 0, "z": 0, "spd": 0}),
            json!({"x": 5000, "z": 5000, "spd": 0}),
            json!({"x": 5020, "z": 5040, "spd": 45}),
            json!({"x": 5100, "z": 5200, "spd": 80}),
        ];

        let (gz, count) = encode_route_gzip("12345", "1", &raw).expect("encode gzip");
        assert_eq!(count, 3);
        assert!(!gz.is_empty());

        let mut dec = GzDecoder::new(&gz[..]);
        let mut plain = String::new();
        dec.read_to_string(&mut plain).expect("gunzip");
        let v: Value = serde_json::from_str(&plain).expect("parse json");

        assert_eq!(v["v"], 1);
        assert_eq!(v["jobId"], "12345");
        assert_eq!(v["gameId"], "1");
        assert_eq!(v["points"].as_array().unwrap().len(), 3);
        assert_eq!(v["points"][0], json!([5000.0, 5000.0, 0.0]));
    }

    #[test]
    fn merge_route_points_combines_session1_and_session2_without_seam_duplicate() {
        let s1 = vec![[100.0, 200.0, 50.0], [400.0, 600.0, 80.0], [800.0, 900.0, 75.0]];
        let s2 = vec![[800.0, 900.0, 0.0], [1100.0, 1300.0, 82.0], [1500.0, 1700.0, 60.0]];

        let merged = merge_route_points(&s1, &s2);
        assert_eq!(merged.len(), 5);
        assert_eq!(merged[0], [100.0, 200.0, 50.0]);
        assert_eq!(merged[2], [800.0, 900.0, 75.0]);
        assert_eq!(merged[3], [1100.0, 1300.0, 82.0]);
        assert_eq!(merged[4], [1500.0, 1700.0, 60.0]);

        // Round-trip gzip encode -> decode
        let (gz, cnt) = encode_tuples_gzip("999", "1", &merged).expect("encode");
        assert_eq!(cnt, 5);
        let decoded = decode_route_bytes(&gz).expect("decode");
        assert_eq!(decoded, merged);
    }
}
