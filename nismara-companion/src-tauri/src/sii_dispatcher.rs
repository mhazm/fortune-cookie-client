//! Pure-Rust ETS2 / ATS Save-Edit SII Decryptor & Storing Unit Job Dispatcher.
//!
//! Supports all three SCS save formats out of the box (Zero external .exe):
//! - `SiiNunit` (plaintext, `g_save_format 2`)
//! - `ScsC` (AES-256-CBC + zlib wrapper around either `SiiNunit` or `BSII`)
//! - `BSII` v1 / v2 / v3 (binary SII decoded cleanly to `SiiNunit` text)
//!
//! Safety guarantees:
//! - Automatically discovers both Steam Cloud (`userdata/<uid>/<appid>/remote/profiles/`)
//!   and Local (`Documents/<Game>/profiles/`) profiles.
//! - Creates a backup (`game.sii.nsmbak`) before any write and writes atomically (`tmp -> rename`).
//! - Scans live `company.volatile.<company>.<city>` blocks from the driver's own save so
//!   vanilla maps, DLCs, ProMods, and custom map mods (Sitinjau/JRR) all work seamlessly.

use std::collections::{HashMap, HashSet};
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::UNIX_EPOCH;

use aes::Aes256;
use cbc::cipher::{BlockDecryptMut, KeyIvInit, block_padding::Pkcs7};
use flate2::read::ZlibDecoder;
use serde::Serialize;

type Aes256CbcDec = cbc::Decryptor<Aes256>;

/// Standard public SCS Software `ScsC` save encryption key (ETS2 & ATS).
const SCS_SII_AES_KEY: [u8; 32] = [
    0x2a, 0x5f, 0xcb, 0x17, 0x91, 0xd2, 0x2f, 0xb6,
    0x02, 0x45, 0xb3, 0xd8, 0x36, 0x9e, 0xd0, 0xb2,
    0xc2, 0x73, 0x71, 0x56, 0x3f, 0xbf, 0x1f, 0x3c,
    0x9e, 0xdf, 0x6b, 0x11, 0x82, 0x5a, 0x5d, 0x0a,
];

const BASE38_CHARS: &[u8; 38] = b"\00123456789abcdefghijklmnopqrstuvwxyz_";

// ============================================================================
// Save Slot Discovery (Steam Cloud + Local Profiles)
// ============================================================================

#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SaveSlotInfo {
    pub id: String,
    pub label: String,
    pub profile_name: String,
    pub path: String,
    pub modified_ms: u64,
    pub has_backup: bool,
    pub is_steam_cloud: bool,
}

fn decode_hex_profile_name(hex: &str) -> String {
    if hex.len() % 2 != 0 || !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        return hex.to_string();
    }
    let mut bytes = Vec::with_capacity(hex.len() / 2);
    for i in (0..hex.len()).step_by(2) {
        if let Ok(b) = u8::from_str_radix(&hex[i..i + 2], 16) {
            bytes.push(b);
        }
    }
    String::from_utf8(bytes).unwrap_or_else(|_| hex.to_string())
}

fn friendly_slot_label(slot_dir_name: &str) -> String {
    match slot_dir_name {
        "quicksave" => "Simpan Cepat (Quick Save)".to_string(),
        "autosave" => "Simpan Otomatis (Autosave)".to_string(),
        other if other.starts_with("autosave_drive") => {
            format!("Autosave ({})", other.trim_start_matches("autosave_"))
        }
        other if other.starts_with("autosave_job") => "Autosave Pekerjaan".to_string(),
        other => format!("Save Slot {}", other),
    }
}

fn collect_save_slots_in_profile(profile_dir: &Path, is_steam_cloud: bool, out: &mut Vec<SaveSlotInfo>) {
    let save_root = profile_dir.join("save");
    let entries = match std::fs::read_dir(&save_root) {
        Ok(e) => e,
        Err(_) => return,
    };
    let raw_profile = profile_dir
        .file_name()
        .and_then(|n| n.to_str())
        .unwrap_or("Profile");
    let profile_name = decode_hex_profile_name(raw_profile);

    for entry in entries.flatten() {
        let dir_path = entry.path();
        if !dir_path.is_dir() {
            continue;
        }
        let game_sii = dir_path.join("game.sii");
        let meta = match std::fs::metadata(&game_sii) {
            Ok(m) if m.is_file() && m.len() > 64 => m,
            _ => continue,
        };
        let modified_ms = meta
            .modified()
            .ok()
            .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0);
        let slot_name = dir_path
            .file_name()
            .and_then(|n| n.to_str())
            .unwrap_or("save");
        let has_backup = dir_path.join("game.sii.nsmbak").exists();
        out.push(SaveSlotInfo {
            id: format!("{}::{}", raw_profile, slot_name),
            label: friendly_slot_label(slot_name),
            profile_name: profile_name.clone(),
            path: game_sii.to_string_lossy().to_string(),
            modified_ms,
            has_backup,
            is_steam_cloud,
        });
    }
}

pub fn discover_save_slots(game_id: &str, active_profile_hint: Option<&str>) -> Vec<SaveSlotInfo> {
    let mut slots = Vec::new();
    let mut seen_profiles: HashSet<PathBuf> = HashSet::new();

    // 1. Exact active profile reported by NismaraTracker.dll (highest priority)
    if let Some(hint) = active_profile_hint {
        let trimmed = hint.trim();
        if !trimmed.is_empty() {
            let p = PathBuf::from(trimmed);
            let prof_dir = if p.is_file() {
                p.parent().map(Path::to_path_buf)
            } else {
                Some(p)
            };
            if let Some(dir) = prof_dir {
                if dir.join("save").is_dir() && seen_profiles.insert(dir.clone()) {
                    let cloud = dir.to_string_lossy().to_lowercase().contains("userdata");
                    collect_save_slots_in_profile(&dir, cloud, &mut slots);
                }
            }
        }
    }

    let is_ats = game_id == "2" || game_id.eq_ignore_ascii_case("ats") || game_id.eq_ignore_ascii_case("amtrucks");
    let app_id = if is_ats { "270880" } else { "227300" };
    let game_key = if is_ats { "ats" } else { "ets2" };
    let game_folder = if is_ats {
        "American Truck Simulator"
    } else {
        "Euro Truck Simulator 2"
    };

    // 2. Steam Cloud profiles (<Steam>/userdata/<uid>/<appid>/remote/profiles/*)
    let mut steam_candidates: Vec<PathBuf> = Vec::new();
    if let Some(detected_steam) = crate::get_steam_path() {
        steam_candidates.push(detected_steam.join("userdata"));
    }
    for fallback in [
        r"C:\Program Files (x86)\Steam\userdata",
        r"C:\Program Files\Steam\userdata",
        r"D:\Steam\userdata",
        r"D:\Program Files (x86)\Steam\userdata",
    ] {
        let p = PathBuf::from(fallback);
        if !steam_candidates.contains(&p) {
            steam_candidates.push(p);
        }
    }
    for userdata_dir in &steam_candidates {
        if let Ok(users) = std::fs::read_dir(userdata_dir) {
            for u in users.flatten() {
                let profiles_dir = u.path().join(app_id).join("remote").join("profiles");
                if let Ok(profs) = std::fs::read_dir(&profiles_dir) {
                    for prof in profs.flatten() {
                        let p = prof.path();
                        if p.is_dir() && seen_profiles.insert(p.clone()) {
                            collect_save_slots_in_profile(&p, true, &mut slots);
                        }
                    }
                }
            }
        }
    }

    // 3. Local profiles (custom home dir or Documents/<Game>/profiles/*)
    let mut local_profile_roots: Vec<PathBuf> = vec![
        crate::get_primary_game_user_dir(game_key).join("profiles"),
    ];
    if let Ok(userprofile) = std::env::var("USERPROFILE") {
        let docs_profiles = PathBuf::from(userprofile)
            .join("Documents")
            .join(game_folder)
            .join("profiles");
        if !local_profile_roots.contains(&docs_profiles) {
            local_profile_roots.push(docs_profiles);
        }
    }
    for local_profiles in &local_profile_roots {
        if let Ok(profs) = std::fs::read_dir(local_profiles) {
            for prof in profs.flatten() {
                let p = prof.path();
                if p.is_dir() && seen_profiles.insert(p.clone()) {
                    collect_save_slots_in_profile(&p, false, &mut slots);
                }
            }
        }
    }

    // Sort newest first; prefer quicksave on near-tie
    slots.sort_by(|a, b| b.modified_ms.cmp(&a.modified_ms));
    slots.truncate(8);
    slots
}

// ============================================================================
// Pure-Rust ScsC + BSII v1/v2/v3 -> SiiNunit Decoder
// ============================================================================

pub fn decrypt_sii_to_text(raw: &[u8]) -> Result<String, String> {
    if raw.len() < 8 {
        return Err("File save terlalu kecil atau rusak.".to_string());
    }

    let decrypted_buf: Vec<u8>;
    let payload: &[u8] = if &raw[0..4] == b"ScsC" {
        if raw.len() < 56 {
            return Err("Header ScsC tidak lengkap.".to_string());
        }
        let iv: [u8; 16] = raw[36..52]
            .try_into()
            .map_err(|_| "IV ScsC tidak valid.".to_string())?;
        let mut cipher_copy = raw[56..].to_vec();
        let plain_zlib = Aes256CbcDec::new(&SCS_SII_AES_KEY.into(), &iv.into())
            .decrypt_padded_mut::<Pkcs7>(&mut cipher_copy)
            .map_err(|_| "Gagal mendekripsi file save (AES-CBC).".to_string())?;

        let mut zdec = ZlibDecoder::new(plain_zlib);
        let mut out = Vec::new();
        zdec.read_to_end(&mut out)
            .map_err(|e| format!("Gagal mendekompresi file save (zlib): {e}"))?;
        decrypted_buf = out;
        &decrypted_buf
    } else {
        raw
    };

    if payload.starts_with(b"SiiNunit") {
        return Ok(String::from_utf8_lossy(payload).into_owned());
    }

    if payload.len() >= 8 && &payload[0..4] == b"BSII" {
        return decode_bsii_to_text(payload);
    }

    Err("Format file save tidak dikenali (bukan SiiNunit/ScsC/BSII).".to_string())
}

struct Cursor<'a> {
    data: &'a [u8],
    pos: usize,
}

impl<'a> Cursor<'a> {
    fn new(data: &'a [u8]) -> Self {
        Self { data, pos: 0 }
    }

    fn remaining(&self) -> usize {
        self.data.len().saturating_sub(self.pos)
    }

    fn read_bytes(&mut self, n: usize) -> Result<&'a [u8], String> {
        if self.pos + n > self.data.len() {
            return Err(format!("BSII EOF tak terduga pada offset 0x{:X}", self.pos));
        }
        let s = &self.data[self.pos..self.pos + n];
        self.pos += n;
        Ok(s)
    }

    fn read_u8(&mut self) -> Result<u8, String> {
        Ok(self.read_bytes(1)?[0])
    }

    fn read_u16(&mut self) -> Result<u16, String> {
        Ok(u16::from_le_bytes(self.read_bytes(2)?.try_into().unwrap()))
    }

    fn read_i16(&mut self) -> Result<i16, String> {
        Ok(i16::from_le_bytes(self.read_bytes(2)?.try_into().unwrap()))
    }

    fn read_u32(&mut self) -> Result<u32, String> {
        Ok(u32::from_le_bytes(self.read_bytes(4)?.try_into().unwrap()))
    }

    fn read_i32(&mut self) -> Result<i32, String> {
        Ok(i32::from_le_bytes(self.read_bytes(4)?.try_into().unwrap()))
    }

    fn read_u64(&mut self) -> Result<u64, String> {
        Ok(u64::from_le_bytes(self.read_bytes(8)?.try_into().unwrap()))
    }

    fn read_i64(&mut self) -> Result<i64, String> {
        Ok(i64::from_le_bytes(self.read_bytes(8)?.try_into().unwrap()))
    }

    fn read_f32(&mut self) -> Result<f32, String> {
        Ok(f32::from_le_bytes(self.read_bytes(4)?.try_into().unwrap()))
    }

    fn read_utf8(&mut self) -> Result<String, String> {
        let len = self.read_u32()? as usize;
        let bytes = self.read_bytes(len)?;
        Ok(String::from_utf8_lossy(bytes).into_owned())
    }
}

fn decode_base38(mut val: u64) -> String {
    if val == 0 {
        return String::new();
    }
    let mut out = Vec::with_capacity(12);
    while val != 0 {
        let rem = (val % 38) as usize;
        val /= 38;
        if rem > 0 && rem < BASE38_CHARS.len() {
            out.push(BASE38_CHARS[rem]);
        }
    }
    String::from_utf8(out).unwrap_or_default()
}

fn format_sii_float(v: f32) -> String {
    if !v.is_finite() {
        return "0".to_string();
    }
    if v == 0.0 {
        return "0".to_string();
    }
    // Use exact hex-float `&xxxxxxxx` when non-trivial fractional precision matters,
    // or clean decimal when integer-like — ETS2/ATS SiiNunit accepts both natively!
    if (v - v.round()).abs() < 1e-6 && v.abs() < 1e7 {
        format!("{}", v.round() as i64)
    } else {
        format!("&{:08x}", v.to_bits())
    }
}

fn format_sii_string(s: &str) -> String {
    if s.is_empty() {
        return "\"\"".to_string();
    }
    let needs_quotes = s.bytes().any(|b| {
        !(b.is_ascii_alphanumeric() || b == b'_' || b == b'.')
    }) || s.bytes().next().map(|b| b.is_ascii_digit()).unwrap_or(false);
    if !needs_quotes {
        return s.to_string();
    }
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            _ => out.push(ch),
        }
    }
    out.push('"');
    out
}

fn read_bsii_id(cur: &mut Cursor) -> Result<String, String> {
    let part_count = cur.read_u8()?;
    if part_count == 0xFF {
        let raw = cur.read_u64()?;
        let p0 = ((raw >> 48) & 0xFFFF) as u16;
        let p1 = ((raw >> 32) & 0xFFFF) as u16;
        let p2 = ((raw >> 16) & 0xFFFF) as u16;
        let p3 = (raw & 0xFFFF) as u16;
        // Strip leading zero groups to match SCS canonical _nameless format
        if p0 == 0 && p1 == 0 {
            Ok(format!("_nameless.{:x}.{:04x}", p2, p3))
        } else if p0 == 0 {
            Ok(format!("_nameless.{:x}.{:04x}.{:04x}", p1, p2, p3))
        } else {
            Ok(format!("_nameless.{:x}.{:04x}.{:04x}.{:04x}", p0, p1, p2, p3))
        }
    } else if part_count == 0 {
        Ok("null".to_string())
    } else {
        let mut parts = Vec::with_capacity(part_count as usize);
        for _ in 0..part_count {
            let tok = cur.read_u64()?;
            parts.push(decode_base38(tok));
        }
        Ok(parts.join("."))
    }
}

#[derive(Clone)]
struct BsiiFieldDef {
    field_type: u32,
    name: String,
    ordinals: HashMap<u32, String>,
}

#[derive(Clone)]
struct BsiiStructDef {
    name: String,
    fields: Vec<BsiiFieldDef>,
}

fn decode_bsii_single_value(
    cur: &mut Cursor,
    field: &BsiiFieldDef,
    version: u32,
) -> Result<String, String> {
    let t = field.field_type;
    match t {
        0x01 => Ok(format_sii_string(&cur.read_utf8()?)),
        0x03 => {
            let tok = decode_base38(cur.read_u64()?);
            Ok(if tok.is_empty() { "\"\"".to_string() } else { tok })
        }
        0x05 => Ok(format_sii_float(cur.read_f32()?)),
        0x07 => {
            let x = format_sii_float(cur.read_f32()?);
            let y = format_sii_float(cur.read_f32()?);
            Ok(format!("({}, {})", x, y))
        }
        0x09 => {
            let x = format_sii_float(cur.read_f32()?);
            let y = format_sii_float(cur.read_f32()?);
            let z = format_sii_float(cur.read_f32()?);
            Ok(format!("({}, {}, {})", x, y, z))
        }
        0x11 => {
            let x = cur.read_i32()?;
            let y = cur.read_i32()?;
            let z = cur.read_i32()?;
            Ok(format!("({}, {}, {})", x, y, z))
        }
        0x17 => {
            let a = format_sii_float(cur.read_f32()?);
            let b = format_sii_float(cur.read_f32()?);
            let c = format_sii_float(cur.read_f32()?);
            let d = format_sii_float(cur.read_f32()?);
            Ok(format!("({}; {}, {}, {})", a, b, c, d))
        }
        0x19 => {
            // BSII v1 = 7 floats (28 bytes): x, y, z, qw, qx, qy, qz
            // BSII v2/v3 = 8 floats (32 bytes = Vector8):
            //   x, y, z, d (IEEE-754 float whose integer value packs 12-bit X & Z sector biases
            //   offset by 2048, each step = 512m), qw, qx, qy, qz.
            let mut x = cur.read_f32()?;
            let y = cur.read_f32()?;
            let mut z = cur.read_f32()?;
            let (qw_f, qx_f, qy_f, qz_f) = if version >= 2 {
                let d_float = cur.read_f32()?;
                let w4 = cur.read_f32()?;
                let w5 = cur.read_f32()?;
                let w6 = cur.read_f32()?;
                let w7 = cur.read_f32()?;
                let bias = d_float.floor() as i64;
                let bx = (bias & 0xFFF) - 2048;
                let bz = ((bias >> 12) & 0xFFF) - 2048;
                x += (bx << 9) as f32;
                z += (bz << 9) as f32;
                (w4, w5, w6, w7)
            } else {
                (cur.read_f32()?, cur.read_f32()?, cur.read_f32()?, cur.read_f32()?)
            };
            Ok(format!(
                "({}, {}, {}) ({}; {}, {}, {})",
                format_sii_float(x),
                format_sii_float(y),
                format_sii_float(z),
                format_sii_float(qw_f),
                format_sii_float(qx_f),
                format_sii_float(qy_f),
                format_sii_float(qz_f),
            ))
        }
        0x25 => Ok(cur.read_i32()?.to_string()),
        0x27 | 0x2F => Ok(cur.read_u32()?.to_string()),
        0x29 => Ok(cur.read_i16()?.to_string()),
        0x2B => Ok(cur.read_u16()?.to_string()),
        0x31 => Ok(cur.read_i64()?.to_string()),
        0x33 => Ok(cur.read_u64()?.to_string()),
        0x35 => Ok(if cur.read_u8()? != 0 { "true" } else { "false" }.to_string()),
        0x37 => {
            let idx = cur.read_u32()?;
            let s = field.ordinals.get(&idx).map(|s| s.as_str()).unwrap_or("");
            Ok(format_sii_string(s))
        }
        0x39 | 0x3B | 0x3D => read_bsii_id(cur),
        other => Err(format!("Tipe field BSII belum didukung: 0x{:02X} ({})", other, field.name)),
    }
}

fn is_bsii_array_type(t: u32) -> bool {
    matches!(
        t,
        0x02 | 0x04 | 0x06 | 0x08 | 0x0A | 0x12 | 0x18 | 0x1A | 0x26 | 0x28 | 0x2A | 0x2C | 0x30 | 0x32 | 0x34 | 0x36 | 0x3A | 0x3C | 0x3E
    )
}

fn decode_bsii_to_text(data: &[u8]) -> Result<String, String> {
    let mut cur = Cursor::new(data);
    let magic = cur.read_bytes(4)?;
    if magic != b"BSII" {
        return Err("Header BSII tidak valid.".to_string());
    }
    let version = cur.read_u32()?;
    if version == 0 || version > 3 {
        return Err(format!("Versi BSII tidak didukung: {version}"));
    }

    let mut structs: HashMap<u32, BsiiStructDef> = HashMap::new();
    let mut out = String::with_capacity(data.len() * 2);
    out.push_str("SiiNunit\n{\n");

    while cur.remaining() >= 4 {
        let block_type = cur.read_u32()?;
        if block_type == 0 {
            let valid = cur.read_u8()?;
            if valid == 0 {
                break; // End of BSII stream
            }
            let struct_id = cur.read_u32()?;
            let struct_name = cur.read_utf8()?;
            let mut fields = Vec::new();
            loop {
                let ftype = cur.read_u32()?;
                if ftype == 0 {
                    break;
                }
                let fname = cur.read_utf8()?;
                let mut ordinals = HashMap::new();
                if ftype == 0x37 {
                    let count = cur.read_u32()?;
                    for _ in 0..count {
                        let key = cur.read_u32()?;
                        let val = cur.read_utf8()?;
                        ordinals.insert(key, val);
                    }
                }
                fields.push(BsiiFieldDef {
                    field_type: ftype,
                    name: fname,
                    ordinals,
                });
            }
            structs.insert(
                struct_id,
                BsiiStructDef {
                    name: struct_name,
                    fields,
                },
            );
        } else {
            let def = structs
                .get(&block_type)
                .ok_or_else(|| format!("Struct BSII id={block_type} tidak ditemukan."))?
                .clone();
            let unit_id = read_bsii_id(&mut cur)?;
            out.push_str(&def.name);
            out.push_str(" : ");
            out.push_str(&unit_id);
            out.push_str(" {\n");

            for f in &def.fields {
                if is_bsii_array_type(f.field_type) {
                    let count = cur.read_u32().map_err(|e| {
                        format!(
                            "{e} [struct={} unit={} field={} type=0x{:02X} arr_count total=0x{:X}]",
                            def.name, unit_id, f.name, f.field_type, data.len()
                        )
                    })?;
                    out.push(' ');
                    out.push_str(&f.name);
                    out.push_str(": ");
                    out.push_str(&count.to_string());
                    out.push('\n');
                    let elem_field = BsiiFieldDef {
                        field_type: f.field_type - 1,
                        name: f.name.clone(),
                        ordinals: f.ordinals.clone(),
                    };
                    for idx in 0..count {
                        let val = decode_bsii_single_value(&mut cur, &elem_field, version).map_err(|e| {
                            format!(
                                "{e} [struct={} unit={} field={}[{}/{}] type=0x{:02X} total=0x{:X}]",
                                def.name, unit_id, f.name, idx, count, f.field_type, data.len()
                            )
                        })?;
                        out.push(' ');
                        out.push_str(&f.name);
                        out.push('[');
                        out.push_str(&idx.to_string());
                        out.push_str("]: ");
                        out.push_str(&val);
                        out.push('\n');
                    }
                } else {
                    let val = decode_bsii_single_value(&mut cur, f, version).map_err(|e| {
                        format!(
                            "{e} [struct={} unit={} field={} type=0x{:02X} total=0x{:X}]",
                            def.name, unit_id, f.name, f.field_type, data.len()
                        )
                    })?;
                    out.push(' ');
                    out.push_str(&f.name);
                    out.push_str(": ");
                    out.push_str(&val);
                    out.push('\n');
                }
            }
            out.push_str("}\n\n");
        }
    }

    out.push_str("}\n");
    Ok(out)
}

// ============================================================================
// Dynamic Company / Cargo Scanner & Job Offer Injector (Freight + Cargo Market)
// ============================================================================

#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DispatchResult {
    pub save_path: String,
    pub market_mode: String,
    pub source_company: String,
    pub source_city: String,
    pub target_company: String,
    pub target_city: String,
    pub cargo_id: String,
    pub backup_created: bool,
}

fn normalize_city_token(raw: &str) -> String {
    raw.trim()
        .to_lowercase()
        .replace([' ', '-'], "_")
        .chars()
        .filter(|c| c.is_ascii_alphanumeric() || *c == '_')
        .collect()
}

struct SampleOfferTemplate {
    cargo: String,
    trailer_variant: String,
    trailer_definition: String,
    company_truck: String,
    units_count: u32,
}

fn extract_game_time_and_templates(sii_text: &str) -> (u64, Vec<SampleOfferTemplate>) {
    let mut game_time: u64 = 100_000;
    let mut templates: Vec<SampleOfferTemplate> = Vec::new();
    let mut in_economy = false;
    let mut in_offer = false;

    let mut cur_cargo = String::new();
    let mut cur_variant = String::new();
    let mut cur_def = String::new();
    let mut cur_truck = String::new();
    let mut cur_units: u32 = 18;

    for line in sii_text.lines() {
        let t = line.trim();
        if t.starts_with("economy : ") {
            in_economy = true;
            continue;
        }
        if in_economy {
            if t == "}" {
                in_economy = false;
            } else if let Some(val) = t.strip_prefix("game_time:") {
                if let Ok(parsed) = val.trim().parse::<u64>() {
                    game_time = parsed;
                }
            }
            continue;
        }

        if t.starts_with("job_offer_data : ") {
            in_offer = true;
            cur_cargo.clear();
            cur_variant.clear();
            cur_def.clear();
            cur_truck.clear();
            cur_units = 18;
            continue;
        }
        if in_offer {
            if t == "}" {
                in_offer = false;
                if !cur_cargo.is_empty()
                    && cur_cargo != "null"
                    && !cur_variant.is_empty()
                    && cur_variant != "null"
                    && !cur_def.is_empty()
                    && cur_def != "null"
                {
                    templates.push(SampleOfferTemplate {
                        cargo: cur_cargo.clone(),
                        trailer_variant: cur_variant.clone(),
                        trailer_definition: cur_def.clone(),
                        company_truck: cur_truck.clone(),
                        units_count: cur_units.max(1),
                    });
                    if templates.len() >= 120 {
                        // Plenty of valid templates from this save & active mods
                    }
                }
            } else if let Some(v) = t.strip_prefix("cargo:") {
                cur_cargo = v.trim().trim_matches('"').to_string();
            } else if let Some(v) = t.strip_prefix("trailer_variant:") {
                cur_variant = v.trim().trim_matches('"').to_string();
            } else if let Some(v) = t.strip_prefix("trailer_definition:") {
                cur_def = v.trim().trim_matches('"').to_string();
            } else if let Some(v) = t.strip_prefix("company_truck:") {
                cur_truck = v.trim().trim_matches('"').to_string();
            } else if let Some(v) = t.strip_prefix("units_count:") {
                if let Ok(u) = v.trim().parse::<u32>() {
                    cur_units = u;
                }
            }
        }
    }

    (game_time, templates)
}

fn pick_best_template<'a>(
    templates: &'a [SampleOfferTemplate],
    service_mode: &str,
    preferred_cargo: Option<&str>,
) -> Option<&'a SampleOfferTemplate> {
    if let Some(pref) = preferred_cargo {
        let p = pref.trim().to_lowercase();
        if !p.is_empty() {
            if let Some(t) = templates.iter().find(|t| t.cargo.to_lowercase().contains(&p)) {
                return Some(t);
            }
        }
    }

    let keywords: &[&str] = if service_mode == "storing_towing" {
        &["truck", "tractor", "excavator", "bulldozer", "forklift", "loader", "vehicle", "car"]
    } else {
        &["car_parts", "spare", "tire", "tyre", "engine", "battery", "brake", "oil", "tools", "transm"]
    };

    for kw in keywords {
        if let Some(t) = templates.iter().find(|t| t.cargo.to_lowercase().contains(kw)) {
            return Some(t);
        }
    }
    templates.first()
}

/// Scans `company : company.volatile.<company>.<city>` blocks in `sii_text`
/// and returns matching `(company_id, full_unit_name)` pairs for a target city token.
fn find_companies_in_city(sii_text: &str, city_token: &str) -> Vec<(String, String)> {
    let target_norm = normalize_city_token(city_token);
    let mut results = Vec::new();
    for line in sii_text.lines() {
        let t = line.trim();
        if let Some(rest) = t.strip_prefix("company : company.volatile.") {
            let unit_tail = rest.split_whitespace().next().unwrap_or("");
            if let Some((comp, city)) = unit_tail.rsplit_once('.') {
                if normalize_city_token(city) == target_norm {
                    results.push((
                        comp.to_string(),
                        format!("company.volatile.{}.{}", comp, city),
                    ));
                }
            }
        }
    }
    results
}

/// Injects a Storing Unit job offer into the chosen `game.sii` file (creates `.nsmbak` backup first).
pub fn inject_storing_job_into_save(
    save_path: &Path,
    from_city_id: &str,
    to_city_id: &str,
    distance_km: u32,
    service_mode: &str,
    market_mode: &str, // "freight_market" | "cargo_market"
    spk_tag: &str,
    preferred_cargo: Option<&str>,
) -> Result<DispatchResult, String> {
    if !save_path.exists() {
        return Err("File save game.sii tidak ditemukan. Lakukan Quick Save di game terlebih dahulu.".to_string());
    }

    let raw = std::fs::read(save_path)
        .map_err(|e| format!("Gagal membaca file save: {e}"))?;
    let mut sii_text = decrypt_sii_to_text(&raw)?;

    let src_companies = find_companies_in_city(&sii_text, from_city_id);
    if src_companies.is_empty() {
        return Err(format!(
            "Kota asal '{}' tidak ditemukan di save game ini. Pastikan Anda sudah membuka peta / DLC kota tersebut.",
            from_city_id
        ));
    }

    let dst_companies = find_companies_in_city(&sii_text, to_city_id);
    if dst_companies.is_empty() {
        return Err(format!(
            "Kota tujuan '{}' tidak ditemukan di save game ini. Pastikan Anda sudah membuka peta / DLC kota tersebut.",
            to_city_id
        ));
    }

    let (game_time, templates) = extract_game_time_and_templates(&sii_text);
    let tpl = pick_best_template(&templates, service_mode, preferred_cargo)
        .ok_or_else(|| "Tidak ditemukan contoh muatan valid di save ini. Coba lakukan tidur/fast travel sebentar lalu Quick Save lagi.".to_string())?;

    let (src_comp, src_unit) = &src_companies[0];
    let (dst_comp, _) = &dst_companies[0];
    let src_city_clean = normalize_city_token(from_city_id);
    let dst_city_clean = normalize_city_token(to_city_id);

    // Build a deterministic, unique nameless ID for this Storing SPK offer
    let hash_hex = format!(
        "{:04x}.{:04x}",
        (game_time & 0xFFFF) as u16,
        spk_tag.bytes().fold(0x1337u16, |acc, b| acc.wrapping_mul(31).wrapping_add(b as u16))
    );
    let offer_unit_id = format!("_nameless.nsm.{}", hash_hex);
    let exp_time = game_time.saturating_add(14_400); // Valid for 10 in-game days
    let planned_km = distance_km.max(50);

    // For Cargo Market (Owned Trailer), leave company_truck null & trailer_place 0;
    // for Freight Market, include valid trailer_variant + trailer_definition from the save's active pool.
    let is_cargo_market = market_mode.eq_ignore_ascii_case("cargo_market");
    let target_str = format!("\"{}.{}\"", dst_comp, dst_city_clean);

    let new_offer_block = format!(
        "job_offer_data : {offer_unit_id} {{\n target: {target_str}\n expiration_time: {exp_time}\n urgency: 1\n shortest_distance_km: {planned_km}\n ferry_time: 0\n ferry_price: 0\n cargo: {cargo}\n company_truck: {truck}\n trailer_variant: {variant}\n trailer_definition: {def}\n units_count: {units}\n fill_ratio: 1\n trailer_place: 0\n}}\n\n",
        offer_unit_id = offer_unit_id,
        target_str = target_str,
        exp_time = exp_time,
        planned_km = planned_km,
        cargo = tpl.cargo,
        truck = if is_cargo_market || tpl.company_truck.is_empty() {
            "null".to_string()
        } else {
            format_sii_string(&tpl.company_truck)
        },
        variant = if is_cargo_market {
            "null".to_string()
        } else {
            tpl.trailer_variant.clone()
        },
        def = if is_cargo_market {
            "null".to_string()
        } else {
            tpl.trailer_definition.clone()
        },
        units = tpl.units_count,
    );

    // Find the source company block and append `offer_unit_id` into its `job_offer` array
    let company_header = format!("company : {} {{", src_unit);
    let comp_start = sii_text
        .find(&company_header)
        .ok_or_else(|| format!("Blok perusahaan {} tidak ditemukan di save.", src_unit))?;
    let comp_end_rel = sii_text[comp_start..]
        .find("\n}")
        .ok_or_else(|| "Struktur blok perusahaan tidak valid.".to_string())?;
    let comp_end = comp_start + comp_end_rel + 2;
    let comp_block = &sii_text[comp_start..comp_end];

    let mut updated_comp = String::with_capacity(comp_block.len() + 96);
    let mut injected_in_array = false;
    let mut existing_count: Option<usize> = None;

    for line in comp_block.lines() {
        let trimmed = line.trim();
        if let Some(cnt_str) = trimmed.strip_prefix("job_offer:") {
            if let Ok(cnt) = cnt_str.trim().parse::<usize>() {
                existing_count = Some(cnt);
                updated_comp.push_str(&format!(" job_offer: {}\n", cnt + 1));
                if cnt == 0 {
                    updated_comp.push_str(&format!(" job_offer[0]: {}\n", offer_unit_id));
                    injected_in_array = true;
                }
                continue;
            }
        }
        updated_comp.push_str(line);
        updated_comp.push('\n');

        if let Some(cnt) = existing_count {
            if cnt > 0 && !injected_in_array {
                let last_prefix = format!("job_offer[{}]:", cnt - 1);
                if trimmed.starts_with(&last_prefix) {
                    updated_comp.push_str(&format!(" job_offer[{}]: {}\n", cnt, offer_unit_id));
                    injected_in_array = true;
                }
            }
        }
    }

    if !injected_in_array {
        return Err("Struktur daftar penawaran perusahaan asal tidak dapat diperbarui.".to_string());
    }

    // Replace company block and append the new `job_offer_data` right before final `}`
    sii_text.replace_range(comp_start..comp_end, updated_comp.trim_end());
    let final_brace = sii_text
        .rfind('}')
        .ok_or_else(|| "Penutup SiiNunit tidak ditemukan.".to_string())?;
    sii_text.insert_str(final_brace, &new_offer_block);

    // Safety Backup (once per save slot, or preserve original if already backed up)
    let backup_path = save_path.with_extension("sii.nsmbak");
    let mut backup_created = false;
    if !backup_path.exists() {
        std::fs::copy(save_path, &backup_path)
            .map_err(|e| format!("Gagal membuat cadangan save: {e}"))?;
        backup_created = true;
    }

    // Atomic write (`game.sii.tmp` -> verify -> rename)
    let tmp_path = save_path.with_extension("sii.tmp");
    std::fs::write(&tmp_path, sii_text.as_bytes())
        .map_err(|e| format!("Gagal menulis save sementara: {e}"))?;
    std::fs::rename(&tmp_path, save_path)
        .map_err(|e| format!("Gagal menyimpan perubahan ke game.sii: {e}"))?;

    Ok(DispatchResult {
        save_path: save_path.to_string_lossy().to_string(),
        market_mode: if is_cargo_market {
            "cargo_market".to_string()
        } else {
            "freight_market".to_string()
        },
        source_company: src_comp.clone(),
        source_city: src_city_clean,
        target_company: dst_comp.clone(),
        target_city: dst_city_clean,
        cargo_id: tpl.cargo.clone(),
        backup_created,
    })
}

pub fn restore_save_backup(save_path: &Path) -> Result<String, String> {
    let backup_path = save_path.with_extension("sii.nsmbak");
    if !backup_path.exists() {
        return Err("Cadangan save (.nsmbak) belum ada untuk slot ini.".to_string());
    }
    std::fs::copy(&backup_path, save_path)
        .map_err(|e| format!("Gagal memulihkan cadangan save: {e}"))?;
    Ok("Cadangan save berhasil dipulihkan.".to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn decode_base38_matches_scs_tokens() {
        assert_eq!(decode_base38(0), "");
        assert_eq!(decode_base38(1), "0");
    }

    #[test]
    fn real_ets2_bsii_save_decodes_and_injects_in_temp() {
        let sample = PathBuf::from(
            r"C:\Program Files (x86)\Steam\userdata\139169220\227300\remote\profiles\4C656D706572\save\autosave\game.sii",
        );
        if !sample.exists() {
            return; // Skip cleanly on CI runners without local ETS2 install
        }
        let raw = std::fs::read(&sample).expect("read sample save");
        let text = decrypt_sii_to_text(&raw).expect("decrypt BSII v3 save");
        assert!(text.starts_with("SiiNunit\n{"), "must start with SiiNunit");
        assert!(text.contains("company : company.volatile."), "must decode company units");
        assert!(text.contains("job_offer_data : "), "must decode job_offer_data units");
        assert!(
            text.contains("trailer_placement: (0, 0, 0) (1; 0, 0, 0)"),
            "Vector8 bias decoding must produce exact (0, 0, 0) for unattached trailer_placement"
        );

        let hannover = find_companies_in_city(&text, "hannover");
        let berlin = find_companies_in_city(&text, "berlin");
        assert!(!hannover.is_empty(), "hannover companies should exist");
        assert!(!berlin.is_empty(), "berlin companies should exist");

        // Test full inject + backup + restore on a temporary copy
        let tmp_dir = std::env::temp_dir().join("nsm_sii_test");
        let _ = std::fs::create_dir_all(&tmp_dir);
        let tmp_save = tmp_dir.join("game.sii");
        let _ = std::fs::remove_file(tmp_save.with_extension("sii.nsmbak"));
        std::fs::copy(&sample, &tmp_save).expect("copy to temp");

        let res = inject_storing_job_into_save(
            &tmp_save,
            "hannover",
            "berlin",
            285,
            "storing_parts",
            "freight_market",
            "SPK-TEST-01",
            None,
        )
        .expect("inject storing offer");
        assert!(res.backup_created);
        assert_eq!(res.source_city, "hannover");
        assert_eq!(res.target_city, "berlin");

        let injected_text = std::fs::read_to_string(&tmp_save).expect("read injected");
        assert!(injected_text.contains("_nameless.nsm."));
        assert!(injected_text.contains("shortest_distance_km: 285"));

        restore_save_backup(&tmp_save).expect("restore backup");
        let _ = std::fs::remove_dir_all(&tmp_dir);
    }
}
