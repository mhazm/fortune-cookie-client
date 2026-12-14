use std::time::{SystemTime, UNIX_EPOCH};

const DPAPI_PREFIX: &str = "NSMDPAPI1:";
const DPAPI_ENTROPY: &[u8] = b"NismaraTracker::TokenVault::v1";

pub fn get_api_base_url() -> String {
    if let Some(dev_url) = option_env!("NISMARA_DEV_API_URL") {
        let cleaned = dev_url.trim().trim_end_matches('/');
        if !cleaned.is_empty() {
            return cleaned.to_string();
        }
    }

    const OBF_URL: [u8; 32] = [
        0xc0, 0xff, 0x92, 0xb1, 0xaf, 0x05, 0x35, 0x5a, 0x33, 0xdc, 0xe3, 0x99, 0xa5, 0x49, 0x6b,
        0x72, 0x16, 0x75, 0xd8, 0xf8, 0x9f, 0xa2, 0x4b, 0x77, 0x01, 0x6d, 0x29, 0xdc, 0xf6, 0xd9,
        0xbb, 0x49,
    ];
    let mut bytes = Vec::with_capacity(OBF_URL.len());
    for (i, &b) in OBF_URL.iter().enumerate() {
        let mask = 0xA3u8 ^ (((i * 29 + 11) & 0xFF) as u8);
        bytes.push(b ^ mask);
    }
    String::from_utf8(bytes).unwrap_or_default()
}

pub fn mask_token_preview(token: &str) -> String {
    let trimmed = token.trim();
    if trimmed.is_empty() {
        return String::new();
    }
    if trimmed.chars().count() <= 8 {
        return "NSM-••••••••".to_string();
    }
    let prefix: String = trimmed.chars().take(8).collect();
    format!("{}••••••••••••", prefix)
}

fn unmask_hmac_key() -> [u8; 32] {
    const OBF_KEY: [u8; 32] = [
        0x13, 0xd1, 0x5b, 0xed, 0x8a, 0x26, 0x48, 0x02, 0x90, 0x00, 0x90, 0xbb, 0x13, 0xd0, 0x8d,
        0x63, 0xf5, 0x2e, 0xb2, 0x4b, 0x9e, 0x16, 0xfa, 0x6a, 0x67, 0xab, 0xc5, 0xef, 0x31, 0x30,
        0xf7, 0x2b,
    ];
    let mut key = [0u8; 32];
    for (i, &b) in OBF_KEY.iter().enumerate() {
        let mask = 0x5Au8 ^ (((i * 19 + 7) & 0xFF) as u8);
        key[i] = b ^ mask;
    }
    key
}

fn sha256_bytes(data: &[u8]) -> [u8; 32] {
    const K: [u32; 64] = [
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2,
    ];

    let mut h: [u32; 8] = [
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
        0x5be0cd19,
    ];

    let bit_len = (data.len() as u64).wrapping_mul(8);
    let mut padded = data.to_vec();
    padded.push(0x80);
    while (padded.len() % 64) != 56 {
        padded.push(0);
    }
    padded.extend_from_slice(&bit_len.to_be_bytes());

    for chunk in padded.chunks_exact(64) {
        let mut w = [0u32; 64];
        for i in 0..16 {
            let j = i * 4;
            w[i] = u32::from_be_bytes([chunk[j], chunk[j + 1], chunk[j + 2], chunk[j + 3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16]
                .wrapping_add(s0)
                .wrapping_add(w[i - 7])
                .wrapping_add(s1);
        }

        let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut hh] = h;
        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ ((!e) & g);
            let temp1 = hh
                .wrapping_add(s1)
                .wrapping_add(ch)
                .wrapping_add(K[i])
                .wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let temp2 = s0.wrapping_add(maj);

            hh = g;
            g = f;
            f = e;
            e = d.wrapping_add(temp1);
            d = c;
            c = b;
            b = a;
            a = temp1.wrapping_add(temp2);
        }

        h[0] = h[0].wrapping_add(a);
        h[1] = h[1].wrapping_add(b);
        h[2] = h[2].wrapping_add(c);
        h[3] = h[3].wrapping_add(d);
        h[4] = h[4].wrapping_add(e);
        h[5] = h[5].wrapping_add(f);
        h[6] = h[6].wrapping_add(g);
        h[7] = h[7].wrapping_add(hh);
    }

    let mut out = [0u8; 32];
    for (i, word) in h.iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
    }
    out
}

fn hmac_sha256_bytes(key: &[u8], msg: &[u8]) -> [u8; 32] {
    let mut block_key = [0u8; 64];
    if key.len() > 64 {
        let digest = sha256_bytes(key);
        block_key[..32].copy_from_slice(&digest);
    } else {
        block_key[..key.len()].copy_from_slice(key);
    }

    let mut ipad = Vec::with_capacity(64 + msg.len());
    let mut opad = Vec::with_capacity(64 + 32);
    for &b in &block_key {
        ipad.push(b ^ 0x36);
        opad.push(b ^ 0x5c);
    }
    ipad.extend_from_slice(msg);
    let inner = sha256_bytes(&ipad);
    opad.extend_from_slice(&inner);
    sha256_bytes(&opad)
}

fn bytes_to_hex_lower(bytes: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        out.push(HEX[(b >> 4) as usize] as char);
        out.push(HEX[(b & 0x0f) as usize] as char);
    }
    out
}

pub fn sha256_bytes_hex_upper(bytes: &[u8]) -> String {
    let digest = sha256_bytes(bytes);
    bytes_to_hex_lower(&digest).to_uppercase()
}

pub fn sha256_file_hex_upper(path: &std::path::Path) -> Option<String> {
    let bytes = std::fs::read(path).ok()?;
    Some(sha256_bytes_hex_upper(&bytes))
}

fn base64_encode(input: &[u8]) -> String {
    const TABLE: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(((input.len() + 2) / 3) * 4);
    for chunk in input.chunks(3) {
        let b0 = chunk[0] as u32;
        let b1 = if chunk.len() > 1 { chunk[1] as u32 } else { 0 };
        let b2 = if chunk.len() > 2 { chunk[2] as u32 } else { 0 };
        let triple = (b0 << 16) | (b1 << 8) | b2;

        out.push(TABLE[((triple >> 18) & 0x3F) as usize] as char);
        out.push(TABLE[((triple >> 12) & 0x3F) as usize] as char);
        out.push(if chunk.len() > 1 {
            TABLE[((triple >> 6) & 0x3F) as usize] as char
        } else {
            '='
        });
        out.push(if chunk.len() > 2 {
            TABLE[(triple & 0x3F) as usize] as char
        } else {
            '='
        });
    }
    out
}

fn base64_decode(input: &str) -> Option<Vec<u8>> {
    fn val(c: u8) -> Option<u32> {
        match c {
            b'A'..=b'Z' => Some((c - b'A') as u32),
            b'a'..=b'z' => Some((c - b'a' + 26) as u32),
            b'0'..=b'9' => Some((c - b'0' + 52) as u32),
            b'+' => Some(62),
            b'/' => Some(63),
            _ => None,
        }
    }

    let bytes: Vec<u8> = input.bytes().filter(|b| !b.is_ascii_whitespace()).collect();
    if bytes.is_empty() || bytes.len() % 4 != 0 {
        return None;
    }

    let mut out = Vec::with_capacity((bytes.len() / 4) * 3);
    for chunk in bytes.chunks_exact(4) {
        let a = val(chunk[0])?;
        let b = val(chunk[1])?;
        let pad2 = chunk[2] == b'=';
        let pad3 = chunk[3] == b'=';
        let c = if pad2 { 0 } else { val(chunk[2])? };
        let d = if pad3 { 0 } else { val(chunk[3])? };
        let triple = (a << 18) | (b << 12) | (c << 6) | d;
        out.push(((triple >> 16) & 0xFF) as u8);
        if !pad2 {
            out.push(((triple >> 8) & 0xFF) as u8);
        }
        if !pad3 {
            out.push((triple & 0xFF) as u8);
        }
    }
    Some(out)
}

#[cfg(target_os = "windows")]
mod win_crypto {
    use super::*;
    use std::ptr;

    #[repr(C)]
    struct CryptDataBlob {
        cb_data: u32,
        pb_data: *mut u8,
    }

    #[link(name = "crypt32")]
    unsafe extern "system" {
        fn CryptProtectData(
            pDataIn: *const CryptDataBlob,
            szDataDescr: *const u16,
            pOptionalEntropy: *const CryptDataBlob,
            pvReserved: *mut core::ffi::c_void,
            pPromptStruct: *mut core::ffi::c_void,
            dwFlags: u32,
            pDataOut: *mut CryptDataBlob,
        ) -> i32;

        fn CryptUnprotectData(
            pDataIn: *const CryptDataBlob,
            ppszDataDescr: *mut *mut u16,
            pOptionalEntropy: *const CryptDataBlob,
            pvReserved: *mut core::ffi::c_void,
            pPromptStruct: *mut core::ffi::c_void,
            dwFlags: u32,
            pDataOut: *mut CryptDataBlob,
        ) -> i32;
    }

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn LocalFree(hMem: *mut core::ffi::c_void) -> *mut core::ffi::c_void;
    }

    #[link(name = "bcrypt")]
    unsafe extern "system" {
        fn BCryptGenRandom(
            hAlgorithm: *mut core::ffi::c_void,
            pbBuffer: *mut u8,
            cbBuffer: u32,
            dwFlags: u32,
        ) -> i32;
    }

    const CRYPTPROTECT_UI_FORBIDDEN: u32 = 0x1;
    const BCRYPT_USE_SYSTEM_PREFERRED_RNG: u32 = 0x00000002;

    pub fn dpapi_protect(plaintext: &str) -> Result<String, String> {
        let mut in_bytes = plaintext.as_bytes().to_vec();
        let mut entropy = DPAPI_ENTROPY.to_vec();
        let in_blob = CryptDataBlob {
            cb_data: in_bytes.len() as u32,
            pb_data: in_bytes.as_mut_ptr(),
        };
        let entropy_blob = CryptDataBlob {
            cb_data: entropy.len() as u32,
            pb_data: entropy.as_mut_ptr(),
        };
        let descr: Vec<u16> = "NismaraDriverSession\0".encode_utf16().collect();
        let mut out_blob = CryptDataBlob {
            cb_data: 0,
            pb_data: ptr::null_mut(),
        };

        let ok = unsafe {
            CryptProtectData(
                &in_blob,
                descr.as_ptr(),
                &entropy_blob,
                ptr::null_mut(),
                ptr::null_mut(),
                CRYPTPROTECT_UI_FORBIDDEN,
                &mut out_blob,
            )
        };

        for b in &mut in_bytes {
            *b = 0;
        }

        if ok == 0 || out_blob.pb_data.is_null() || out_blob.cb_data == 0 {
            return Err("CryptProtectData failed".to_string());
        }

        let slice = unsafe { std::slice::from_raw_parts(out_blob.pb_data, out_blob.cb_data as usize) };
        let b64 = base64_encode(slice);
        unsafe {
            ptr::write_bytes(out_blob.pb_data, 0, out_blob.cb_data as usize);
            LocalFree(out_blob.pb_data as *mut core::ffi::c_void);
        }

        Ok(format!("{}{}", DPAPI_PREFIX, b64))
    }

    pub fn dpapi_unprotect(sealed: &str) -> Option<String> {
        let stripped = sealed.trim().strip_prefix(DPAPI_PREFIX)?;
        let mut encrypted = base64_decode(stripped)?;
        if encrypted.is_empty() {
            return None;
        }

        let mut entropy = DPAPI_ENTROPY.to_vec();
        let in_blob = CryptDataBlob {
            cb_data: encrypted.len() as u32,
            pb_data: encrypted.as_mut_ptr(),
        };
        let entropy_blob = CryptDataBlob {
            cb_data: entropy.len() as u32,
            pb_data: entropy.as_mut_ptr(),
        };
        let mut out_blob = CryptDataBlob {
            cb_data: 0,
            pb_data: ptr::null_mut(),
        };

        let ok = unsafe {
            CryptUnprotectData(
                &in_blob,
                ptr::null_mut(),
                &entropy_blob,
                ptr::null_mut(),
                ptr::null_mut(),
                CRYPTPROTECT_UI_FORBIDDEN,
                &mut out_blob,
            )
        };

        if ok == 0 || out_blob.pb_data.is_null() || out_blob.cb_data == 0 {
            return None;
        }

        let slice = unsafe { std::slice::from_raw_parts(out_blob.pb_data, out_blob.cb_data as usize) };
        let token = String::from_utf8(slice.to_vec()).ok();
        unsafe {
            ptr::write_bytes(out_blob.pb_data, 0, out_blob.cb_data as usize);
            LocalFree(out_blob.pb_data as *mut core::ffi::c_void);
        }
        token.map(|s| s.trim().to_string()).filter(|s| !s.is_empty())
    }

    pub fn random_bytes_16() -> [u8; 16] {
        let mut buf = [0u8; 16];
        let status = unsafe {
            BCryptGenRandom(
                ptr::null_mut(),
                buf.as_mut_ptr(),
                buf.len() as u32,
                BCRYPT_USE_SYSTEM_PREFERRED_RNG,
            )
        };
        if status != 0 {
            let now = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .unwrap_or_default()
                .as_nanos();
            let raw = now.to_le_bytes();
            buf.copy_from_slice(&raw);
        }
        buf
    }
}

#[cfg(not(target_os = "windows"))]
mod win_crypto {
    use super::*;
    use std::io::Read;

    pub fn dpapi_protect(plaintext: &str) -> Result<String, String> {
        let b64 = base64_encode(plaintext.as_bytes());
        Ok(format!("NSMB641:{}", b64))
    }

    pub fn dpapi_unprotect(sealed: &str) -> Option<String> {
        let stripped = sealed.trim().strip_prefix("NSMB641:")?;
        let bytes = base64_decode(stripped)?;
        String::from_utf8(bytes).ok().map(|s| s.trim().to_string())
    }

    pub fn random_bytes_16() -> [u8; 16] {
        let mut buf = [0u8; 16];
        if let Ok(mut f) = std::fs::File::open("/dev/urandom") {
            let _ = f.read_exact(&mut buf);
        }
        buf
    }
}

pub fn protect_token(plaintext: &str) -> Result<String, String> {
    win_crypto::dpapi_protect(plaintext.trim())
}

pub fn unprotect_token(sealed: &str) -> Option<String> {
    win_crypto::dpapi_unprotect(sealed)
}

const JOB_VAULT_PREFIX: &str = "NSMJOB1:";
const JOB_VAULT_DOMAIN: &str = "nismara:job-vault:v1|";
const JOB_VAULT_MAC_PREFIX: &[u8] = b"NSMJOB1|";

fn derive_job_vault_key(driver_token: &str) -> [u8; 32] {
    let mut base_key = unmask_hmac_key();
    let msg = format!("{}{}", JOB_VAULT_DOMAIN, driver_token);
    let derived = hmac_sha256_bytes(&base_key, msg.as_bytes());
    for b in &mut base_key {
        *b = 0;
    }
    derived
}

fn apply_sha256_ctr_xor(vault_key: &[u8; 32], nonce: &[u8], input: &[u8]) -> Vec<u8> {
    let mut ctr_buf = [0u8; 52];
    ctr_buf[..32].copy_from_slice(vault_key);
    ctr_buf[32..48].copy_from_slice(&nonce[..16]);

    let mut out = vec![0u8; input.len()];
    let mut counter: u32 = 0;
    let mut offset = 0usize;
    while offset < input.len() {
        ctr_buf[48..52].copy_from_slice(&counter.to_be_bytes());
        let keystream = sha256_bytes(&ctr_buf);
        let chunk = (input.len() - offset).min(32);
        for i in 0..chunk {
            out[offset + i] = input[offset + i] ^ keystream[i];
        }
        offset += chunk;
        counter = counter.wrapping_add(1);
    }
    for b in &mut ctr_buf {
        *b = 0;
    }
    out
}

#[allow(dead_code)]
pub fn seal_job_vault_blob(plaintext_utf8: &str, driver_token: &str) -> Option<String> {
    if driver_token.is_empty() {
        return None;
    }
    let mut vault_key = derive_job_vault_key(driver_token);
    let nonce = win_crypto::random_bytes_16();
    let ciphertext = apply_sha256_ctr_xor(&vault_key, &nonce, plaintext_utf8.as_bytes());

    let mut mac_input = Vec::with_capacity(JOB_VAULT_MAC_PREFIX.len() + 16 + ciphertext.len());
    mac_input.extend_from_slice(JOB_VAULT_MAC_PREFIX);
    mac_input.extend_from_slice(&nonce);
    mac_input.extend_from_slice(&ciphertext);
    let mac = hmac_sha256_bytes(&vault_key, &mac_input);
    for b in &mut vault_key {
        *b = 0;
    }

    let mut blob = Vec::with_capacity(16 + ciphertext.len() + 32);
    blob.extend_from_slice(&nonce);
    blob.extend_from_slice(&ciphertext);
    blob.extend_from_slice(&mac);

    Some(format!("{}{}", JOB_VAULT_PREFIX, base64_encode(&blob)))
}

pub fn unseal_job_vault_blob(sealed: &str, driver_token: &str) -> Option<String> {
    if driver_token.is_empty() {
        return None;
    }
    let stripped = sealed.trim().strip_prefix(JOB_VAULT_PREFIX)?;
    let blob = base64_decode(stripped)?;
    if blob.len() < 48 {
        return None;
    }

    let nonce = &blob[..16];
    let ct_len = blob.len() - 48;
    let ciphertext = &blob[16..16 + ct_len];
    let provided_mac = &blob[16 + ct_len..];

    let mut vault_key = derive_job_vault_key(driver_token);
    let mut mac_input = Vec::with_capacity(JOB_VAULT_MAC_PREFIX.len() + 16 + ct_len);
    mac_input.extend_from_slice(JOB_VAULT_MAC_PREFIX);
    mac_input.extend_from_slice(nonce);
    mac_input.extend_from_slice(ciphertext);
    let expected_mac = hmac_sha256_bytes(&vault_key, &mac_input);

    let mut diff = 0u8;
    for i in 0..32 {
        diff |= expected_mac[i] ^ provided_mac[i];
    }
    if diff != 0 {
        for b in &mut vault_key {
            *b = 0;
        }
        return None;
    }

    let plaintext = apply_sha256_ctr_xor(&vault_key, nonce, ciphertext);
    for b in &mut vault_key {
        *b = 0;
    }
    String::from_utf8(plaintext).ok()
}

pub fn sanitize_header_value(raw: &str, max_len: usize) -> String {
    let filtered: String = raw
        .chars()
        .filter(|&c| (c as u32) >= 0x20 && (c as u32) <= 0x7E)
        .take(max_len)
        .collect();
    filtered.trim().to_string()
}

pub fn get_device_os() -> &'static str {
    #[cfg(target_os = "windows")]
    {
        "Windows"
    }
    #[cfg(target_os = "macos")]
    {
        "macOS"
    }
    #[cfg(target_os = "linux")]
    {
        "Linux"
    }
    #[cfg(not(any(target_os = "windows", target_os = "macos", target_os = "linux")))]
    {
        "Desktop"
    }
}

pub fn get_device_name() -> String {
    #[cfg(target_os = "windows")]
    {
        if let Ok(name) = std::env::var("COMPUTERNAME") {
            let clean = sanitize_header_value(&name, 64);
            if !clean.is_empty() {
                return clean;
            }
        }
        "Windows-PC".to_string()
    }
    #[cfg(not(target_os = "windows"))]
    {
        if let Ok(name) = std::env::var("HOSTNAME") {
            let clean = sanitize_header_value(&name, 64);
            if !clean.is_empty() {
                return clean;
            }
        }
        if let Ok(name) = std::fs::read_to_string("/etc/hostname") {
            let clean = sanitize_header_value(&name, 64);
            if !clean.is_empty() {
                return clean;
            }
        }
        "Desktop-PC".to_string()
    }
}

pub fn get_device_id_hash() -> String {
    #[cfg(target_os = "windows")]
    let mut seed = {
        use winreg::enums::{HKEY_LOCAL_MACHINE, KEY_READ, KEY_WOW64_64KEY};
        use winreg::RegKey;
        let hklm = RegKey::predef(HKEY_LOCAL_MACHINE);
        hklm.open_subkey_with_flags("SOFTWARE\\Microsoft\\Cryptography", KEY_READ | KEY_WOW64_64KEY)
            .ok()
            .and_then(|k| k.get_value::<String, _>("MachineGuid").ok())
            .map(|s| sanitize_header_value(&s, 128).to_lowercase())
            .unwrap_or_default()
    };
    #[cfg(not(target_os = "windows"))]
    let mut seed = std::fs::read_to_string("/etc/machine-id")
        .ok()
        .map(|s| sanitize_header_value(&s, 128).to_lowercase())
        .unwrap_or_default();

    if seed.is_empty() {
        seed = get_device_name().to_lowercase();
    }
    let material = format!("{}:nismara-device:v1", seed);
    let full_hex = bytes_to_hex_lower(&sha256_bytes(material.as_bytes()));
    full_hex.chars().take(24).collect()
}

pub fn build_signed_headers(
    method: &str,
    endpoint_with_query: &str,
    body_bytes: &[u8],
    token: &str,
    companion_version: &str,
    active_game: Option<&str>,
) -> Vec<(String, String)> {
    let canonical_path = endpoint_with_query
        .split('?')
        .next()
        .unwrap_or(endpoint_with_query);
    let ts = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs()
        .to_string();
    let nonce = bytes_to_hex_lower(&win_crypto::random_bytes_16());
    let body_sha = bytes_to_hex_lower(&sha256_bytes(body_bytes));

    let canonical = format!(
        "{}\n{}\n{}\n{}\n{}\n{}",
        method.to_uppercase(),
        canonical_path,
        ts,
        nonce,
        body_sha,
        token
    );

    let mut key = unmask_hmac_key();
    let sig = bytes_to_hex_lower(&hmac_sha256_bytes(&key, canonical.as_bytes()));
    for b in &mut key {
        *b = 0;
    }

    let mut headers = Vec::new();
    headers.push(("Content-Type".to_string(), "application/json".to_string()));
    if !token.is_empty() {
        headers.push(("Authorization".to_string(), format!("Bearer {}", token)));
    }
    headers.push(("X-Plugin-Version".to_string(), companion_version.to_string()));
    headers.push((
        "X-Nismara-Client".to_string(),
        format!("nismara-companion/{}", companion_version),
    ));
    headers.push(("X-Nismara-Device-Id".to_string(), get_device_id_hash()));
    headers.push(("X-Nismara-Device-Name".to_string(), get_device_name()));
    headers.push(("X-Nismara-Device-Os".to_string(), get_device_os().to_string()));
    if let Some(game) = active_game {
        let clean_game = sanitize_header_value(game, 64);
        if !clean_game.is_empty() {
            headers.push(("X-Nismara-Game".to_string(), clean_game));
        }
    }
    headers.push(("X-Nismara-Timestamp".to_string(), ts));
    headers.push(("X-Nismara-Nonce".to_string(), nonce));
    headers.push(("X-Nismara-Signature".to_string(), sig));
    headers
}

pub struct HttpResponse {
    pub status: u16,
    pub body: String,
}

fn split_base_url(base_url: &str) -> Result<(bool, String, u16), String> {
    let clean = base_url.trim().trim_end_matches('/');
    let (is_https, rest, default_port) = if let Some(r) = clean.strip_prefix("https://") {
        (true, r, 443u16)
    } else if let Some(r) = clean.strip_prefix("http://") {
        (false, r, 80u16)
    } else {
        return Err("Invalid API scheme".to_string());
    };

    let authority = rest.split('/').next().unwrap_or(rest);
    if let Some((h, p)) = authority.rsplit_once(':') {
        if let Ok(port) = p.parse::<u16>() {
            return Ok((is_https, h.to_string(), port));
        }
    }
    Ok((is_https, authority.to_string(), default_port))
}

#[cfg(target_os = "windows")]
pub fn perform_signed_http(
    method: &str,
    endpoint_with_query: &str,
    body_opt: Option<&str>,
    token_opt: Option<&str>,
    companion_version: &str,
    active_game: Option<&str>,
) -> Result<HttpResponse, String> {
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
        fn WinHttpReceiveResponse(
            hRequest: HINTERNET,
            lpReserved: *mut core::ffi::c_void,
        ) -> i32;
        fn WinHttpQueryHeaders(
            hRequest: HINTERNET,
            dwInfoLevel: u32,
            pwszName: *const u16,
            lpBuffer: *mut core::ffi::c_void,
            lpdwBufferLength: *mut u32,
            lpdwIndex: *mut u32,
        ) -> i32;
        fn WinHttpQueryDataAvailable(
            hRequest: HINTERNET,
            lpdwNumberOfBytesAvailable: *mut u32,
        ) -> i32;
        fn WinHttpReadData(
            hRequest: HINTERNET,
            lpBuffer: *mut core::ffi::c_void,
            dwNumberOfBytesToRead: u32,
            lpdwNumberOfBytesRead: *mut u32,
        ) -> i32;
        fn WinHttpCloseHandle(hInternet: HINTERNET) -> i32;
    }

    let base_url = get_api_base_url();
    let (is_https, host, port) = split_base_url(&base_url)?;
    let body_bytes = body_opt.map(|s| s.as_bytes()).unwrap_or(&[]);
    let token = token_opt.unwrap_or("").trim();
    let headers_vec = build_signed_headers(
        method,
        endpoint_with_query,
        body_bytes,
        token,
        companion_version,
        active_game,
    );

    let mut headers_str = String::new();
    for (k, v) in headers_vec {
        headers_str.push_str(&format!("{}: {}\r\n", k, v));
    }

    let to_wide = |s: &str| -> Vec<u16> { s.encode_utf16().chain(std::iter::once(0)).collect() };
    let agent_w = to_wide("NismaraCompanion/1.0");
    let host_w = to_wide(&host);
    let method_w = to_wide(&method.to_uppercase());
    let path_w = to_wide(endpoint_with_query);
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

        WinHttpSetTimeouts(h_session, 5000, 5000, 10000, 10000);

        let h_connect = WinHttpConnect(h_session, host_w.as_ptr(), port, 0);
        if h_connect.is_null() {
            WinHttpCloseHandle(h_session);
            return Err("Gagal menghubungi server Nismara Cloud".to_string());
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
            return Err("WinHttpOpenRequest failed".to_string());
        }

        let opt_ptr = if body_bytes.is_empty() {
            ptr::null_mut()
        } else {
            body_bytes.as_ptr() as *mut core::ffi::c_void
        };
        let opt_len = body_bytes.len() as u32;

        let sent = WinHttpSendRequest(
            h_request,
            headers_w.as_ptr(),
            headers_w.len() as u32,
            opt_ptr,
            opt_len,
            opt_len,
            0,
        );
        if sent == 0 || WinHttpReceiveResponse(h_request, ptr::null_mut()) == 0 {
            WinHttpCloseHandle(h_request);
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            return Err("Tidak dapat terhubung ke server Nismara Cloud".to_string());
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

        let mut resp_bytes = Vec::new();
        loop {
            let mut avail: u32 = 0;
            if WinHttpQueryDataAvailable(h_request, &mut avail) == 0 || avail == 0 {
                break;
            }
            let mut chunk = vec![0u8; avail as usize];
            let mut read: u32 = 0;
            if WinHttpReadData(
                h_request,
                chunk.as_mut_ptr() as *mut core::ffi::c_void,
                avail,
                &mut read,
            ) == 0
                || read == 0
            {
                break;
            }
            resp_bytes.extend_from_slice(&chunk[..read as usize]);
        }

        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);

        Ok(HttpResponse {
            status: status_code as u16,
            body: String::from_utf8_lossy(&resp_bytes).to_string(),
        })
    }
}

#[cfg(not(target_os = "windows"))]
pub fn perform_signed_http(
    method: &str,
    endpoint_with_query: &str,
    body_opt: Option<&str>,
    token_opt: Option<&str>,
    companion_version: &str,
    active_game: Option<&str>,
) -> Result<HttpResponse, String> {
    use std::process::Command;

    let base_url = get_api_base_url();
    let full_url = format!("{}{}", base_url.trim_end_matches('/'), endpoint_with_query);
    let body_bytes = body_opt.map(|s| s.as_bytes()).unwrap_or(&[]);
    let token = token_opt.unwrap_or("").trim();
    let headers_vec = build_signed_headers(
        method,
        endpoint_with_query,
        body_bytes,
        token,
        companion_version,
        active_game,
    );

    let mut cmd = Command::new("curl");
    cmd.arg("-sS")
        .arg("-X")
        .arg(method.to_uppercase())
        .arg("-w")
        .arg("\n%{http_code}");
    for (k, v) in headers_vec {
        cmd.arg("-H").arg(format!("{}: {}", k, v));
    }
    if let Some(b) = body_opt {
        cmd.arg("-d").arg(b);
    }
    cmd.arg(&full_url);

    let out = cmd
        .output()
        .map_err(|e| format!("Curl error: {}", e))?;
    let text = String::from_utf8_lossy(&out.stdout).to_string();
    let (body_part, code_part) = text.rsplit_once('\n').unwrap_or((&text, "0"));
    let status = code_part.trim().parse::<u16>().unwrap_or(0);
    Ok(HttpResponse {
        status,
        body: body_part.to_string(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn api_url_and_hmac_match_server() {
        assert_eq!(get_api_base_url(), "https://companion.nismara.web.id");

        let body_sha = bytes_to_hex_lower(&sha256_bytes(br#"{"hello":"world"}"#));
        assert_eq!(
            body_sha,
            "93a23971a914e5eacbf0a8d25154cda309c3c1c72fbb9914d47c60f3cb681588"
        );

        let canonical = format!(
            "POST\n/api/tracker/me\n1700000000\n0123456789abcdef0123456789abcdef\n{}\nNSM-TEST-TOKEN-12345",
            body_sha
        );
        let key = unmask_hmac_key();
        let sig = bytes_to_hex_lower(&hmac_sha256_bytes(&key, canonical.as_bytes()));
        assert_eq!(
            sig,
            "7d6decf78e3cf52c363a1df79329547b8f2a077fa9c72eacd77d9b6cf3affd9b"
        );
    }

    #[test]
    fn dpapi_token_roundtrip_works() {
        let token = "NSM-UNITTEST-9988776655";
        let sealed = protect_token(token).expect("DPAPI seal failed");
        assert!(sealed.starts_with("NSMDPAPI1:"));
        assert!(!sealed.contains(token));
        let restored = unprotect_token(&sealed).expect("DPAPI unseal failed");
        assert_eq!(restored, token);
    }

    #[test]
    fn job_vault_roundtrip_and_tamper_rejected() {
        let token = "NSM-TEST-VAULT-TOKEN-99999";
        let json = r#"{"clientJobUuid":"550e8400-e29b-41d4-a716-446655440000","distanceKm":1941.2,"cargoName":"Milk"}"#;
        let sealed = seal_job_vault_blob(json, token).expect("seal failed");
        assert!(sealed.starts_with("NSMJOB1:"));
        assert!(!sealed.contains("Milk"));

        let restored = unseal_job_vault_blob(&sealed, token).expect("unseal failed");
        assert_eq!(restored, json);

        // Wrong token must fail MAC check
        assert!(unseal_job_vault_blob(&sealed, "NSM-WRONG-TOKEN").is_none());

        // Flip 1 character inside base64 payload -> must fail MAC check
        let mut tampered = sealed.clone().into_bytes();
        let idx = tampered.len() - 6;
        tampered[idx] = if tampered[idx] == b'A' { b'B' } else { b'A' };
        let tampered_str = String::from_utf8(tampered).unwrap();
        assert!(unseal_job_vault_blob(&tampered_str, token).is_none());
    }
}
