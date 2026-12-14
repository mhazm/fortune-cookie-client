//! Nismara Radio: in-game voice over the community Mumble server.
//!
//! The Rust process owns the voice engine (it keeps running in tray mode),
//! while the in-game phone UI talks to it through the JSON state/command files.
use std::collections::{HashMap, VecDeque};
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

use bytes::Bytes;
use cpal::traits::{DeviceTrait, HostTrait, StreamTrait};
use cpal::SampleFormat;
use mumble_client_protocol::pki_types::{CertificateDer, PrivateKeyDer, PrivatePkcs8KeyDer};
use mumble_client_protocol::tls::ClientIdentity;
use mumble_client_protocol::voice::OutgoingAudio;
use mumble_client_protocol::{ConnectConfig, Event, VoiceEvent, VoiceTransport, connect};
use opus::{Application, Channels, Decoder, Encoder};
use serde::{Deserialize, Serialize};
use tokio::sync::mpsc;

const SAMPLE_RATE: u32 = 48000;
const FRAME_SAMPLES: usize = 960; // 20 ms at 48 kHz
const FRAME_MS: u64 = 20;
/// 40 ms jitter buffer prefill per speaker before draining (absorbs network jitter).
const JITTER_PREBUFFER_SAMPLES: usize = FRAME_SAMPLES * 2;
/// 240 ms hard cap per speaker buffer (drops oldest samples under heavy lag).
const MAX_SPEAKER_BUFFER_SAMPLES: usize = FRAME_SAMPLES * 12;
/// 160 ms hard cap on mic capture queue.
const MAX_MIC_BUFFER_SAMPLES: usize = FRAME_SAMPLES * 8;
/// Prune silent speaker mixer/decoder states after 6 seconds.
const SPEAKER_STREAM_IDLE_MS: u128 = 6000;
pub const DEFAULT_VOLUME: f32 = 0.5;
pub const DEFAULT_PTT_VK: u32 = 0x56; // V
static CONNECTED: AtomicBool = AtomicBool::new(false);

struct ConnectedGuard;
impl Drop for ConnectedGuard {
    fn drop(&mut self) {
        CONNECTED.store(false, Ordering::Relaxed);
    }
}

struct RadioAudioPowerGuard;
impl RadioAudioPowerGuard {
    fn activate() -> Self {
        crate::set_radio_audio_active(true);
        Self
    }
}
impl Drop for RadioAudioPowerGuard {
    fn drop(&mut self) {
        crate::set_radio_audio_active(false);
    }
}

/// Registers the calling audio thread with Windows MMCSS ("Pro Audio") when `avrt.dll`
/// is available (loaded dynamically so Wine/Proton or stripped systems never fail to load).
#[cfg(target_os = "windows")]
fn boost_current_audio_thread_mmcss() {
    use std::cell::Cell;
    use std::ffi::c_void;

    thread_local! {
        static BOOSTED: Cell<bool> = const { Cell::new(false) };
    }
    if BOOSTED.with(|c| c.get()) {
        return;
    }
    BOOSTED.with(|c| c.set(true));

    type AvSetMmThreadCharacteristicsWFn =
        unsafe extern "system" fn(*const u16, *mut u32) -> *mut c_void;

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn LoadLibraryW(lp_lib_file_name: *const u16) -> *mut c_void;
        fn GetProcAddress(h_module: *mut c_void, lp_proc_name: *const u8) -> *mut c_void;
    }

    unsafe {
        let dll_name: Vec<u16> = "avrt.dll\0".encode_utf16().collect();
        let hmod = LoadLibraryW(dll_name.as_ptr());
        if hmod.is_null() {
            return;
        }
        let proc = GetProcAddress(hmod, b"AvSetMmThreadCharacteristicsW\0".as_ptr());
        if proc.is_null() {
            return;
        }
        let func: AvSetMmThreadCharacteristicsWFn = std::mem::transmute(proc);
        let task_name: Vec<u16> = "Pro Audio\0".encode_utf16().collect();
        let mut task_index: u32 = 0;
        let _ = func(task_name.as_ptr(), &mut task_index);
    }
}

#[cfg(not(target_os = "windows"))]
fn boost_current_audio_thread_mmcss() {}

/// Linear resampler converting an arbitrary input sample rate to 48 kHz mono.
struct LinearInputResampler {
    step: f64, // in_rate / out_rate
    pos: f64,
    prev: f32,
    has_prev: bool,
}

impl LinearInputResampler {
    fn new(in_rate: u32, out_rate: u32) -> Self {
        let step = (in_rate.max(1) as f64) / (out_rate.max(1) as f64);
        Self {
            step,
            pos: 0.0,
            prev: 0.0,
            has_prev: false,
        }
    }

    fn reset(&mut self) {
        self.pos = 0.0;
        self.prev = 0.0;
        self.has_prev = false;
    }

    fn push_sample(&mut self, sample: f32, out: &mut VecDeque<f32>) {
        if !self.has_prev {
            self.prev = sample;
            self.has_prev = true;
            return;
        }
        while self.pos < 1.0 {
            let t = self.pos as f32;
            let interp = self.prev + (sample - self.prev) * t;
            out.push_back(interp);
            self.pos += self.step;
        }
        self.pos -= 1.0;
        self.prev = sample;
    }
}

struct SpeakerPlayback {
    buf: VecDeque<f32>,
    buffering: bool,
    last_seen_ms: u128,
}

fn mix_next_48k_sample(mixers: &mut HashMap<u32, SpeakerPlayback>) -> f32 {
    let mut sum = 0.0f32;
    for sp in mixers.values_mut() {
        if sp.buffering {
            continue;
        }
        if let Some(s) = sp.buf.pop_front() {
            sum += s;
        } else {
            sp.buffering = true;
        }
    }
    sum
}

/// Transparent linear gain below 0.85, gentle soft-clipper above 0.85 for multi-speaker mixing.
#[inline]
fn soft_limit(sample: f32) -> f32 {
    let a = sample.abs();
    if a <= 0.85 {
        sample
    } else {
        sample.signum() * (0.85 + 0.15 * ((a - 0.85) / 0.15).tanh())
    }
}

// ============================================================================
// Settings (persisted in Companion config.dat)
// ============================================================================

#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RadioSettings {
    pub enabled: bool,
    /// Playback volume, 0.0 - 1.0. Default 50%.
    pub volume: f32,
    /// Empty means the system default device.
    pub input_device: String,
    /// Empty means the system default device.
    pub output_device: String,
    pub channel: String,
    pub ptt_vk: u32,
    /// host:port fallback when the tracker token endpoint is unreachable.
    pub server: String,
}

impl Default for RadioSettings {
    fn default() -> Self {
        Self {
            enabled: false,
            volume: DEFAULT_VOLUME,
            input_device: String::new(),
            output_device: String::new(),
            channel: "Global".to_string(),
            ptt_vk: DEFAULT_PTT_VK,
            server: String::new(),
        }
    }
}

fn config_path() -> std::path::PathBuf {
    crate::get_companion_data_dir().join("config.dat")
}

pub fn load_settings() -> RadioSettings {
    let kv = crate::read_kv_config(&config_path());
    let mut s = RadioSettings::default();
    if let Some(v) = kv.get("radio_enabled") {
        s.enabled = v == "1" || v.eq_ignore_ascii_case("true");
    }
    if let Some(v) = kv.get("radio_volume") {
        s.volume = v
            .parse::<f32>()
            .unwrap_or(DEFAULT_VOLUME)
            .clamp(0.0, 1.0);
    }
    if let Some(v) = kv.get("radio_input_device") {
        s.input_device = v.clone();
    }
    if let Some(v) = kv.get("radio_output_device") {
        s.output_device = v.clone();
    }
    if let Some(v) = kv.get("radio_channel") {
        if !v.trim().is_empty() {
            s.channel = v.clone();
        }
    }
    if let Some(v) = kv.get("radio_ptt_vk") {
        s.ptt_vk = v.parse::<u32>().unwrap_or(DEFAULT_PTT_VK);
    }
    if let Some(v) = kv.get("radio_server") {
        s.server = v.clone();
    }
    s
}

pub fn save_settings(s: &RadioSettings) -> Result<(), String> {
    let s = s.clone();
    crate::update_companion_config_kv(move |kv| {
        kv.insert(
            "radio_enabled".into(),
            if s.enabled { "1" } else { "0" }.into(),
        );
        kv.insert("radio_volume".into(), format!("{:.3}", s.volume.clamp(0.0, 1.0)));
        kv.insert("radio_input_device".into(), s.input_device.clone());
        kv.insert("radio_output_device".into(), s.output_device.clone());
        kv.insert("radio_channel".into(), s.channel.clone());
        kv.insert("radio_ptt_vk".into(), s.ptt_vk.to_string());
        kv.insert("radio_server".into(), s.server.clone());
    })
}

// ============================================================================
// Audio device discovery
// ============================================================================

#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct AudioDeviceList {
    pub input: Vec<String>,
    pub output: Vec<String>,
}

fn device_name(device: &cpal::Device) -> String {
    device
        .description()
        .map(|d| d.name().to_string())
        .unwrap_or_default()
}

pub fn collect_audio_devices() -> AudioDeviceList {
    let host = cpal::default_host();
    let mut input = Vec::new();
    let mut output = Vec::new();

    if let Ok(devices) = host.input_devices() {
        for d in devices {
            let name = device_name(&d);
            if !name.is_empty() && !input.contains(&name) {
                input.push(name);
            }
        }
    }
    if let Ok(devices) = host.output_devices() {
        for d in devices {
            let name = device_name(&d);
            if !name.is_empty() && !output.contains(&name) {
                output.push(name);
            }
        }
    }

    AudioDeviceList { input, output }
}

fn find_input_device(host: &cpal::Host, wanted: &str) -> Option<cpal::Device> {
    if !wanted.trim().is_empty() {
        if let Ok(devices) = host.input_devices() {
            for d in devices {
                if device_name(&d) == wanted {
                    return Some(d);
                }
            }
        }
    }
    host.default_input_device()
}

fn find_output_device(host: &cpal::Host, wanted: &str) -> Option<cpal::Device> {
    if !wanted.trim().is_empty() {
        if let Ok(devices) = host.output_devices() {
            for d in devices {
                if device_name(&d) == wanted {
                    return Some(d);
                }
            }
        }
    }
    host.default_output_device()
}

// ============================================================================
// Engine
// ============================================================================

struct Engine {
    stop: Arc<AtomicBool>,
    ptt: Arc<AtomicBool>,
    volume: Arc<AtomicU32>,
    channel_tx: mpsc::UnboundedSender<String>,
    thread: Option<std::thread::JoinHandle<()>>,
}

static ENGINE: OnceLock<Mutex<Option<Engine>>> = OnceLock::new();

fn engine_slot() -> &'static Mutex<Option<Engine>> {
    ENGINE.get_or_init(|| Mutex::new(None))
}

#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct RadioStatus {
    pub running: bool,
    pub connected: bool,
    pub transmitting: bool,
    pub volume: f32,
}

pub fn status() -> RadioStatus {
    let connected = CONNECTED.load(Ordering::Relaxed);
    let guard = engine_slot().lock().unwrap_or_else(|e| e.into_inner());
    match guard.as_ref() {
        Some(e) => RadioStatus {
            running: true,
            connected,
            transmitting: e.ptt.load(Ordering::Relaxed),
            volume: f32::from_bits(e.volume.load(Ordering::Relaxed)),
        },
        None => RadioStatus {
            running: false,
            connected: false,
            transmitting: false,
            volume: load_settings().volume,
        },
    }
}

pub fn set_ptt(down: bool) {
    let guard = engine_slot().lock().unwrap_or_else(|e| e.into_inner());
    if let Some(e) = guard.as_ref() {
        e.ptt.store(down, Ordering::Relaxed);
    }
}

pub fn set_volume(volume: f32) {
    let v = volume.clamp(0.0, 1.0);
    let guard = engine_slot().lock().unwrap_or_else(|e| e.into_inner());
    if let Some(e) = guard.as_ref() {
        e.volume.store(v.to_bits(), Ordering::Relaxed);
    }
}

pub fn switch_channel(channel: &str) -> bool {
    let guard = engine_slot().lock().unwrap_or_else(|e| e.into_inner());
    if let Some(e) = guard.as_ref() {
        clear_speakers();
        return e.channel_tx.send(channel.to_string()).is_ok();
    }
    false
}

pub fn start(settings: &RadioSettings) -> Result<(), String> {
    stop();

    let stop = Arc::new(AtomicBool::new(false));
    let ptt = Arc::new(AtomicBool::new(false));
    let volume = Arc::new(AtomicU32::new(settings.volume.clamp(0.0, 1.0).to_bits()));
    let (channel_tx, channel_rx) = mpsc::unbounded_channel();

    let settings = settings.clone();
    let (stop_t, ptt_t, volume_t) = (stop.clone(), ptt.clone(), volume.clone());
    let thread = std::thread::Builder::new()
        .name("nismara-radio".into())
        .spawn(move || run_engine(settings, stop_t, ptt_t, volume_t, channel_rx))
        .map_err(|e| format!("Gagal menjalankan thread radio: {e}"))?;

    let mut guard = engine_slot().lock().unwrap_or_else(|e| e.into_inner());
    *guard = Some(Engine {
        stop,
        ptt,
        volume,
        channel_tx,
        thread: Some(thread),
    });
    Ok(())
}

pub fn stop() {
    let engine = {
        let mut guard = engine_slot().lock().unwrap_or_else(|e| e.into_inner());
        guard.take()
    };
    if let Some(mut e) = engine {
        e.stop.store(true, Ordering::Relaxed);
        if let Some(thread) = e.thread.take() {
            let _ = thread.join();
        }
    }
    clear_speakers();
}

fn parse_server(raw: &str) -> (String, u16) {
    let raw = raw.trim();
    if let Some((host, port)) = raw.rsplit_once(':') {
        if let Ok(p) = port.parse::<u16>() {
            return (host.to_string(), p);
        }
    }
    (raw.to_string(), 64738)
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct RadioTokenData {
    server_address: String,
    server_port: u16,
    #[serde(default)]
    server_password: String,
    username: String,
    channel: String,
}

fn identity_paths() -> (std::path::PathBuf, std::path::PathBuf) {
    let dir = crate::get_companion_data_dir();
    (
        dir.join("radio_identity_cert.der"),
        dir.join("radio_identity_key.der"),
    )
}

/// Loads (or creates once) the client identity certificate used to authenticate
/// to Mumble, and returns it with its SHA-1 hash (the hash Murmur registers).
fn prepare_identity() -> Result<(ClientIdentity, String), String> {
    let (cert_path, key_path) = identity_paths();
    let existing = std::fs::read(&cert_path)
        .ok()
        .zip(std::fs::read(&key_path).ok());

    let (cert_der, key_der) = match existing {
        Some((c, k)) if !c.is_empty() && !k.is_empty() => (c, k),
        _ => {
            let generated =
                rcgen::generate_simple_self_signed(vec!["nismara-companion".to_string()])
                    .map_err(|e| format!("Gagal membuat identitas radio: {e}"))?;
            let cert = generated.cert.der().to_vec();
            let key = generated.signing_key.serialize_der();
            let _ = std::fs::create_dir_all(crate::get_companion_data_dir());
            std::fs::write(&cert_path, &cert)
                .map_err(|e| format!("Gagal menyimpan sertifikat radio: {e}"))?;
            std::fs::write(&key_path, &key)
                .map_err(|e| format!("Gagal menyimpan kunci radio: {e}"))?;
            (cert, key)
        }
    };

    let hash = mumble_client_protocol::tls::cert_hash(&cert_der);
    let identity = ClientIdentity {
        chain: vec![CertificateDer::from(cert_der)],
        key: PrivateKeyDer::Pkcs8(PrivatePkcs8KeyDer::from(key_der)),
    };
    Ok((identity, hash))
}

fn fetch_radio_token(cert_hash: &str, channel: &str) -> Result<RadioTokenData, String> {
    let token = crate::resolve_driver_token_with_migration();
    if token.trim().is_empty() {
        return Err("Token driver belum dikonfigurasi".to_string());
    }
    let body = serde_json::json!({ "certHash": cert_hash, "channel": channel }).to_string();
    let resp = crate::security::perform_signed_http(
        "POST",
        "/api/tracker/radio/token",
        Some(&body),
        Some(&token),
        env!("CARGO_PKG_VERSION"),
        None,
    )?;
    if resp.status >= 400 {
        return Err(format!(
            "HTTP {}: {}",
            resp.status,
            resp.body.chars().take(200).collect::<String>()
        ));
    }
    let parsed: serde_json::Value =
        serde_json::from_str(&resp.body).map_err(|e| format!("Respon token radio tidak valid: {e}"))?;
    let data = parsed
        .get("data")
        .ok_or_else(|| "Respon token radio tanpa data".to_string())?;
    serde_json::from_value::<RadioTokenData>(data.clone())
        .map_err(|e| format!("Data token radio tidak lengkap: {e}"))
}

fn run_engine(
    mut settings: RadioSettings,
    stop: Arc<AtomicBool>,
    ptt: Arc<AtomicBool>,
    volume: Arc<AtomicU32>,
    mut channel_rx: mpsc::UnboundedReceiver<String>,
) {
    let _power_guard = RadioAudioPowerGuard::activate();

    let runtime = match tokio::runtime::Builder::new_multi_thread()
        .worker_threads(2)
        .enable_all()
        .build()
    {
        Ok(rt) => rt,
        Err(err) => {
            crate::companion_log("ERROR", &format!("[RADIO] Gagal membuat runtime: {err}"));
            return;
        }
    };

    runtime.block_on(async move {
        let mut backoff = Duration::from_secs(3);

        while !stop.load(Ordering::Relaxed) {
            // Drain any pending live channel switch before reconnecting
            while let Ok(ch) = channel_rx.try_recv() {
                if !ch.trim().is_empty() {
                    settings.channel = ch;
                }
            }

            let started = Instant::now();
            match run_session(
                &mut settings,
                Arc::clone(&stop),
                Arc::clone(&ptt),
                Arc::clone(&volume),
                &mut channel_rx,
            )
            .await
            {
                Ok(()) => break,
                Err(err) => {
                    // Never print the Mumble address; only distinct errors are logged.
                    let redacted = redact_address(&err);
                    static LAST_ERROR: Mutex<Option<(String, Instant)>> = Mutex::new(None);
                    let mut last = LAST_ERROR.lock().unwrap_or_else(|e| e.into_inner());
                    let should_log = match last.as_ref() {
                        Some((msg, at)) => msg != &redacted || at.elapsed() >= Duration::from_secs(60),
                        None => true,
                    };
                    if should_log {
                        crate::companion_log("ERROR", &format!("[RADIO] {redacted}"));
                        *last = Some((redacted, Instant::now()));
                    }
                    drop(last);

                    if started.elapsed() >= Duration::from_secs(30) {
                        backoff = Duration::from_secs(3);
                    }
                    // Keep the retry responsive to a stop request.
                    let mut waited = Duration::ZERO;
                    while waited < backoff && !stop.load(Ordering::Relaxed) {
                        tokio::time::sleep(Duration::from_secs(1)).await;
                        waited += Duration::from_secs(1);
                    }
                    backoff = (backoff * 2).min(Duration::from_secs(30));
                }
            }
        }
    });
}

/// Masks host:port occurrences so logs never expose the Mumble address.
fn redact_address(message: &str) -> String {
    let mut out = message.to_string();
    if let Ok(settings) = std::fs::read_to_string(config_path()) {
        for line in settings.lines() {
            if let Some(rest) = line.trim().strip_prefix("radio_server=") {
                let raw = rest.trim();
                if !raw.is_empty() {
                    out = out.replace(raw, "<mumble>");
                    let host = raw.rsplit_once(':').map(|(h, _)| h).unwrap_or(raw);
                    if !host.is_empty() {
                        out = out.replace(host, "<mumble>");
                    }
                }
            }
        }
    }
    out
}

async fn run_session(
    settings: &mut RadioSettings,
    stop: Arc<AtomicBool>,
    ptt: Arc<AtomicBool>,
    volume: Arc<AtomicU32>,
    channel_rx: &mut mpsc::UnboundedReceiver<String>,
) -> Result<(), String> {
    let (identity, cert_hash) = prepare_identity()?;
    let credentials = fetch_radio_token(&cert_hash, &settings.channel).ok();
    if credentials.is_none() {
        crate::companion_log(
            "WARN ",
            "[RADIO] Token radio tidak tersedia, memakai fallback config lokal.",
        );
    }

    let (host, port, username, password, channel) = if let Some(c) = credentials {
        (
            c.server_address,
            c.server_port,
            c.username,
            if c.server_password.trim().is_empty() {
                None
            } else {
                Some(c.server_password)
            },
            c.channel,
        )
    } else {
        let (h, p) = parse_server(&settings.server);
        (h, p, "Nismara Companion".to_string(), None, settings.channel.clone())
    };

    if host.trim().is_empty() {
        return Err("Server Mumble belum diatur".to_string());
    }

    let connection = connect(ConnectConfig {
        host: host.clone(),
        port,
        username,
        password,
        tokens: Vec::new(),
        identity: Some(identity),
        verify_cert: Arc::new(|_cert| true),
        login_timeout: Duration::from_secs(10),
    })
    .await
    .map_err(|e| format!("Gagal terhubung ke Mumble: {e:?}"))?;

    let handle = connection.handle.clone();
    let join_channel_by_name = |target: &str| -> bool {
        let channel_id = {
            let state = handle.state();
            state
                .channels
                .values()
                .find(|c| c.name.eq_ignore_ascii_case(target))
                .map(|c| c.id)
        };
        if let Some(id) = channel_id {
            let _ = handle.join_channel(id);
            true
        } else {
            false
        }
    };

    // Join the requested channel by name (fallback: stay in root).
    let _ = join_channel_by_name(&channel);

    CONNECTED.store(true, Ordering::Relaxed);
    let _connected_guard = ConnectedGuard;

    let server_addr = tokio::net::lookup_host((host.as_str(), port))
        .await
        .map_err(|e| format!("Gagal resolve alamat Mumble: {e}"))?
        .next()
        .ok_or_else(|| "Alamat Mumble tidak ditemukan".to_string())?;

    let (voice, mut voice_events) = VoiceTransport::start(handle.clone(), server_addr)
        .await
        .map_err(|e| format!("Gagal memulai voice transport: {e}"))?;
    let voice = Arc::new(voice);

    // ---- audio devices (universal sample rates + F32/I16/U16 + safe hotplug recovery) ----
    let audio_host = cpal::default_host();
    let audio_error = Arc::new(AtomicBool::new(false));
    let audio_started_at = Instant::now();

    let make_err_handler = |kind: &'static str, flag: Arc<AtomicBool>| {
        let last_logged = Mutex::new(None::<Instant>);
        move |err: cpal::Error| {
            let err_kind = err.kind();
            let should_log = {
                let mut guard = last_logged.lock().unwrap_or_else(|e| e.into_inner());
                let ok = guard.map(|t| t.elapsed() >= Duration::from_secs(15)).unwrap_or(true);
                if ok {
                    *guard = Some(Instant::now());
                }
                ok
            };
            if should_log {
                crate::companion_log(
                    "WARN ",
                    &format!("[RADIO] Audio {kind} event ({err_kind:?}): {err}"),
                );
            }
            // Only reconnect Mumble on genuine device unplug/invalidation after startup settle.
            // Virtual drivers (e.g. SteelSeries Sonar) can emit transient callbacks right after
            // stream start that must NOT tear down the voice session.
            if matches!(
                err_kind,
                cpal::ErrorKind::DeviceNotAvailable | cpal::ErrorKind::StreamInvalidated
            ) && audio_started_at.elapsed() >= Duration::from_secs(3)
            {
                flag.store(true, Ordering::Relaxed);
            }
        }
    };

    let in_dev = find_input_device(&audio_host, &settings.input_device)
        .ok_or_else(|| "Tidak ada mikrofon yang tersedia".to_string())?;
    let in_cfg = in_dev
        .default_input_config()
        .map_err(|e| format!("Konfigurasi mikrofon gagal: {e}"))?;
    let in_channels = (in_cfg.channels() as usize).max(1);
    let in_rate = in_cfg.sample_rate();
    let mic_buf = Arc::new(Mutex::new(VecDeque::<f32>::new()));

    let mic_cb = Arc::clone(&mic_buf);
    let ptt_cb = Arc::clone(&ptt);
    let in_err_cb = make_err_handler("mic", Arc::clone(&audio_error));
    let in_stream = match in_cfg.sample_format() {
        SampleFormat::F32 => {
            let mut resampler = LinearInputResampler::new(in_rate, SAMPLE_RATE);
            in_dev
                .build_input_stream(
                    in_cfg.config(),
                    move |data: &[f32], _| {
                        boost_current_audio_thread_mmcss();
                        if !ptt_cb.load(Ordering::Relaxed) {
                            resampler.reset();
                            return;
                        }
                        let mut b = mic_cb.lock().unwrap_or_else(|e| e.into_inner());
                        for frame in data.chunks(in_channels) {
                            resampler.push_sample(frame[0], &mut b);
                        }
                        while b.len() > MAX_MIC_BUFFER_SAMPLES {
                            b.pop_front();
                        }
                    },
                    in_err_cb,
                    None,
                )
                .map_err(|e| format!("Gagal membuka mikrofon: {e}"))?
        }
        SampleFormat::I16 => {
            let mut resampler = LinearInputResampler::new(in_rate, SAMPLE_RATE);
            in_dev
                .build_input_stream(
                    in_cfg.config(),
                    move |data: &[i16], _| {
                        boost_current_audio_thread_mmcss();
                        if !ptt_cb.load(Ordering::Relaxed) {
                            resampler.reset();
                            return;
                        }
                        let mut b = mic_cb.lock().unwrap_or_else(|e| e.into_inner());
                        for frame in data.chunks(in_channels) {
                            resampler.push_sample(frame[0] as f32 / 32768.0, &mut b);
                        }
                        while b.len() > MAX_MIC_BUFFER_SAMPLES {
                            b.pop_front();
                        }
                    },
                    in_err_cb,
                    None,
                )
                .map_err(|e| format!("Gagal membuka mikrofon: {e}"))?
        }
        SampleFormat::U16 => {
            let mut resampler = LinearInputResampler::new(in_rate, SAMPLE_RATE);
            in_dev
                .build_input_stream(
                    in_cfg.config(),
                    move |data: &[u16], _| {
                        boost_current_audio_thread_mmcss();
                        if !ptt_cb.load(Ordering::Relaxed) {
                            resampler.reset();
                            return;
                        }
                        let mut b = mic_cb.lock().unwrap_or_else(|e| e.into_inner());
                        for frame in data.chunks(in_channels) {
                            resampler.push_sample((frame[0] as f32 - 32768.0) / 32768.0, &mut b);
                        }
                        while b.len() > MAX_MIC_BUFFER_SAMPLES {
                            b.pop_front();
                        }
                    },
                    in_err_cb,
                    None,
                )
                .map_err(|e| format!("Gagal membuka mikrofon: {e}"))?
        }
        other => return Err(format!("Format mikrofon {other:?} belum didukung")),
    };
    in_stream
        .play()
        .map_err(|e| format!("Gagal memutar mikrofon: {e}"))?;

    let out_dev = find_output_device(&audio_host, &settings.output_device)
        .ok_or_else(|| "Tidak ada speaker yang tersedia".to_string())?;
    let out_cfg = out_dev
        .default_output_config()
        .map_err(|e| format!("Konfigurasi speaker gagal: {e}"))?;
    let out_channels = (out_cfg.channels() as usize).max(1);
    let out_rate = out_cfg.sample_rate();
    let speaker_mixers = Arc::new(Mutex::new(HashMap::<u32, SpeakerPlayback>::new()));

    let mix_cb = Arc::clone(&speaker_mixers);
    let vol_cb = Arc::clone(&volume);
    let out_err_cb = make_err_handler("speaker", Arc::clone(&audio_error));
    let ratio = SAMPLE_RATE as f64 / out_rate.max(1) as f64;
    let out_stream = match out_cfg.sample_format() {
        SampleFormat::F32 => {
            let mut frac = 1.0f64;
            let mut cur = 0.0f32;
            out_dev
                .build_output_stream(
                    out_cfg.config(),
                    move |data: &mut [f32], _| {
                        boost_current_audio_thread_mmcss();
                        let gain = f32::from_bits(vol_cb.load(Ordering::Relaxed));
                        let mut mixers = mix_cb.lock().unwrap_or_else(|e| e.into_inner());
                        for frame in data.chunks_mut(out_channels) {
                            while frac >= 1.0 {
                                cur = mix_next_48k_sample(&mut mixers);
                                frac -= 1.0;
                            }
                            let out_val = soft_limit(cur * gain);
                            for s in frame.iter_mut() {
                                *s = out_val;
                            }
                            frac += ratio;
                        }
                    },
                    out_err_cb,
                    None,
                )
                .map_err(|e| format!("Gagal membuka speaker: {e}"))?
        }
        SampleFormat::I16 => {
            let mut frac = 1.0f64;
            let mut cur = 0.0f32;
            out_dev
                .build_output_stream(
                    out_cfg.config(),
                    move |data: &mut [i16], _| {
                        boost_current_audio_thread_mmcss();
                        let gain = f32::from_bits(vol_cb.load(Ordering::Relaxed));
                        let mut mixers = mix_cb.lock().unwrap_or_else(|e| e.into_inner());
                        for frame in data.chunks_mut(out_channels) {
                            while frac >= 1.0 {
                                cur = mix_next_48k_sample(&mut mixers);
                                frac -= 1.0;
                            }
                            let out_val = (soft_limit(cur * gain) * 32767.0) as i16;
                            for s in frame.iter_mut() {
                                *s = out_val;
                            }
                            frac += ratio;
                        }
                    },
                    out_err_cb,
                    None,
                )
                .map_err(|e| format!("Gagal membuka speaker: {e}"))?
        }
        SampleFormat::U16 => {
            let mut frac = 1.0f64;
            let mut cur = 0.0f32;
            out_dev
                .build_output_stream(
                    out_cfg.config(),
                    move |data: &mut [u16], _| {
                        boost_current_audio_thread_mmcss();
                        let gain = f32::from_bits(vol_cb.load(Ordering::Relaxed));
                        let mut mixers = mix_cb.lock().unwrap_or_else(|e| e.into_inner());
                        for frame in data.chunks_mut(out_channels) {
                            while frac >= 1.0 {
                                cur = mix_next_48k_sample(&mut mixers);
                                frac -= 1.0;
                            }
                            let out_val = ((soft_limit(cur * gain) * 0.5 + 0.5) * 65535.0) as u16;
                            for s in frame.iter_mut() {
                                *s = out_val;
                            }
                            frac += ratio;
                        }
                    },
                    out_err_cb,
                    None,
                )
                .map_err(|e| format!("Gagal membuka speaker: {e}"))?
        }
        other => return Err(format!("Format speaker {other:?} belum didukung")),
    };
    out_stream
        .play()
        .map_err(|e| format!("Gagal memutar speaker: {e}"))?;

    crate::companion_log(
        "INFO ",
        &format!(
            "[RADIO] Audio siap (channel {channel}, mic {in_rate}Hz -> 48kHz, speaker {out_rate}Hz, volume {:.0}%).",
            f32::from_bits(volume.load(Ordering::Relaxed)) * 100.0
        ),
    );

    // Control events -> voice transport.
    let voice_ctrl = Arc::clone(&voice);
    let connection_lost = Arc::new(AtomicBool::new(false));
    let lost_flag = Arc::clone(&connection_lost);
    let mut connection = connection;
    tokio::spawn(async move {
        while let Some(ev) = connection.events.recv().await {
            match ev {
                Event::CryptSetup(setup) => voice_ctrl.on_crypt_setup(setup),
                Event::UdpTunnel(packet) => voice_ctrl.on_tunnel(packet),
                Event::Disconnected(_) => {
                    lost_flag.store(true, Ordering::Relaxed);
                    break;
                }
                _ => {}
            }
        }
        lost_flag.store(true, Ordering::Relaxed);
    });

    // Received voice -> per-speaker Opus decoder -> per-speaker jitter buffer -> parallel mixer.
    let mixers_rx = Arc::clone(&speaker_mixers);
    let handle_rx = handle.clone();
    let rx_stop = Arc::clone(&stop);
    tokio::spawn(async move {
        let mut decoders: HashMap<u32, (Decoder, u128)> = HashMap::new();
        let mut pcm = vec![0f32; 5760];
        let mut last_prune = Instant::now();

        while let Some(ev) = voice_events.recv().await {
            if rx_stop.load(Ordering::Relaxed) {
                break;
            }
            if let VoiceEvent::Packet(pkt) = ev {
                let now = now_ms();
                let name = handle_rx
                    .state()
                    .users
                    .get(&pkt.session)
                    .map(|u| u.name.clone())
                    .unwrap_or_else(|| format!("#{}", pkt.session));
                touch_speaker(pkt.session, name);

                let entry = match decoders.entry(pkt.session) {
                    std::collections::hash_map::Entry::Occupied(o) => o.into_mut(),
                    std::collections::hash_map::Entry::Vacant(v) => {
                        match Decoder::new(SAMPLE_RATE, Channels::Mono) {
                            Ok(dec) => v.insert((dec, now)),
                            Err(_) => continue,
                        }
                    }
                };
                entry.1 = now;

                if let Ok(n) = entry.0.decode_float(&pkt.payload, &mut pcm, false) {
                    let mut mixers = mixers_rx.lock().unwrap_or_else(|e| e.into_inner());
                    let sp = mixers.entry(pkt.session).or_insert_with(|| SpeakerPlayback {
                        buf: VecDeque::with_capacity(MAX_SPEAKER_BUFFER_SAMPLES),
                        buffering: true,
                        last_seen_ms: now,
                    });
                    sp.last_seen_ms = now;
                    for s in &pcm[..n] {
                        sp.buf.push_back(*s);
                    }
                    while sp.buf.len() > MAX_SPEAKER_BUFFER_SAMPLES {
                        sp.buf.pop_front();
                    }
                    if sp.buffering && sp.buf.len() >= JITTER_PREBUFFER_SAMPLES {
                        sp.buffering = false;
                    }
                }

                if last_prune.elapsed() >= Duration::from_secs(3) {
                    last_prune = Instant::now();
                    decoders.retain(|_, (_, ts)| now.saturating_sub(*ts) <= SPEAKER_STREAM_IDLE_MS);
                    let mut mixers = mixers_rx.lock().unwrap_or_else(|e| e.into_inner());
                    mixers.retain(|_, sp| {
                        !sp.buf.is_empty() || now.saturating_sub(sp.last_seen_ms) <= SPEAKER_STREAM_IDLE_MS
                    });
                }
            }
        }
    });

    // Mic (already resampled to 48 kHz mono) -> Opus -> Mumble while PTT is held.
    let voice_tx = Arc::clone(&voice);
    let mic_tx = Arc::clone(&mic_buf);
    let ptt_tx = Arc::clone(&ptt);
    let tx_stop = Arc::clone(&stop);
    tokio::spawn(async move {
        let mut encoder = match Encoder::new(SAMPLE_RATE, Channels::Mono, Application::Voip) {
            Ok(e) => e,
            Err(_) => return,
        };
        encoder.set_bitrate(opus::Bitrate::Bits(32000)).ok();
        let mut tick = tokio::time::interval(Duration::from_millis(FRAME_MS));
        let mut out = vec![0u8; 4000];
        let mut samples = vec![0f32; FRAME_SAMPLES];
        let mut was_talking = false;
        let mut last_payload: Vec<u8> = Vec::new();

        loop {
            tick.tick().await;
            if tx_stop.load(Ordering::Relaxed) {
                break;
            }
            let talking = ptt_tx.load(Ordering::Relaxed);
            if !talking {
                if was_talking && !last_payload.is_empty() {
                    voice_tx.send_audio(OutgoingAudio::new(
                        Bytes::from(last_payload.clone()),
                        2,
                        true,
                    ));
                }
                was_talking = false;
                let mut b = mic_tx.lock().unwrap_or_else(|e| e.into_inner());
                b.clear();
                continue;
            }
            was_talking = true;

            {
                let mut b = mic_tx.lock().unwrap_or_else(|e| e.into_inner());
                if b.len() < FRAME_SAMPLES {
                    continue;
                }
                for s in samples.iter_mut() {
                    *s = b.pop_front().unwrap_or(0.0);
                }
            }

            if let Ok(n) = encoder.encode_float(&samples, &mut out) {
                last_payload = out[..n].to_vec();
                voice_tx.send_audio(OutgoingAudio::new(Bytes::copy_from_slice(&out[..n]), 2, false));
            }
        }
    });

    while !stop.load(Ordering::Relaxed) {
        if connection_lost.load(Ordering::Relaxed) {
            handle.disconnect();
            return Err("Koneksi Mumble terputus".to_string());
        }
        if audio_error.load(Ordering::Relaxed) {
            handle.disconnect();
            return Err("Device audio terputus, menyambung ulang...".to_string());
        }
        // Handle instant in-session channel switching without dropping Mumble or audio streams
        while let Ok(new_ch) = channel_rx.try_recv() {
            if !new_ch.trim().is_empty() && !new_ch.eq_ignore_ascii_case(&settings.channel) {
                settings.channel = new_ch.clone();
                clear_speakers();
                speaker_mixers.lock().unwrap_or_else(|e| e.into_inner()).clear();
                if join_channel_by_name(&new_ch) {
                    crate::companion_log("INFO ", &format!("[RADIO] Pindah ke channel {new_ch}."));
                }
            }
        }
        tokio::time::sleep(Duration::from_millis(80)).await;
    }
    handle.disconnect();
    Ok(())
}

// ============================================================================
// IPC bridge with the in-game phone UI (JSON files in the Companion data dir)
// ============================================================================

const COMMAND_FILE: &str = "radio_command.json";
const STATE_FILE: &str = "radio_state.json";
const SPEAKER_TIMEOUT_MS: u128 = 2000;

#[derive(Clone, Debug, Default, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct RadioCommand {
    running: Option<bool>,
    ptt_down: Option<bool>,
    volume: Option<f32>,
    channel: Option<String>,
    input_device: Option<String>,
    output_device: Option<String>,
}

#[derive(Clone)]
struct Speaker {
    session: u32,
    name: String,
    last_seen_ms: u128,
}

static SPEAKERS: OnceLock<Mutex<Vec<Speaker>>> = OnceLock::new();

fn speakers_slot() -> &'static Mutex<Vec<Speaker>> {
    SPEAKERS.get_or_init(|| Mutex::new(Vec::new()))
}

fn now_ms() -> u128 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis())
        .unwrap_or(0)
}

fn touch_speaker(session: u32, name: String) {
    let mut list = speakers_slot().lock().unwrap_or_else(|e| e.into_inner());
    let now = now_ms();
    list.retain(|s| now.saturating_sub(s.last_seen_ms) <= SPEAKER_TIMEOUT_MS);
    if let Some(s) = list.iter_mut().find(|s| s.session == session) {
        s.name = name;
        s.last_seen_ms = now;
    } else {
        list.push(Speaker {
            session,
            name,
            last_seen_ms: now,
        });
    }
}

fn clear_speakers() {
    let mut list = speakers_slot().lock().unwrap_or_else(|e| e.into_inner());
    list.clear();
}

fn current_speakers() -> Vec<String> {
    let mut list = speakers_slot().lock().unwrap_or_else(|e| e.into_inner());
    let now = now_ms();
    list.retain(|s| now.saturating_sub(s.last_seen_ms) <= SPEAKER_TIMEOUT_MS);
    let mut names: Vec<String> = list.iter().map(|s| s.name.clone()).collect();
    names.sort();
    names.dedup();
    names
}

fn write_state_file() {
    static LAST_SIG: Mutex<Option<(String, Instant)>> = Mutex::new(None);
    static DEVICES: OnceLock<Mutex<(Instant, AudioDeviceList)>> = OnceLock::new();
    let devices = {
        let cache = DEVICES.get_or_init(|| Mutex::new((Instant::now(), collect_audio_devices())));
        let mut guard = cache.lock().unwrap_or_else(|e| e.into_inner());
        if guard.0.elapsed() > Duration::from_secs(30) {
            *guard = (Instant::now(), collect_audio_devices());
        }
        guard.1.clone()
    };

    let st = status();
    let settings = load_settings();

    // Log only state transitions (connected / disconnected), never periodic ticks.
    static PREV_CONNECTED: Mutex<Option<bool>> = Mutex::new(None);
    {
        let mut prev = PREV_CONNECTED.lock().unwrap_or_else(|e| e.into_inner());
        match *prev {
            None => *prev = Some(st.connected),
            Some(p) if p != st.connected => {
                *prev = Some(st.connected);
                if st.connected {
                    crate::companion_log(
                        "INFO ",
                        &format!("[RADIO] Tersambung (channel {}).", settings.channel),
                    );
                } else {
                    crate::companion_log("INFO ", "[RADIO] Terputus.");
                }
            }
            _ => {}
        }
    }

    let speakers = current_speakers();
    // Compare state WITHOUT `updatedAt` so idle tray mode writes ZERO times to SSD.
    let sig = serde_json::json!({
        "running": st.running,
        "connected": st.connected,
        "transmitting": st.transmitting,
        "volume": (st.volume * 1000.0).round() as i32,
        "channel": settings.channel,
        "inputDevice": settings.input_device,
        "outputDevice": settings.output_device,
        "inputDevices": devices.input,
        "outputDevices": devices.output,
        "speakers": speakers,
    })
    .to_string();

    {
        let last = LAST_SIG.lock().unwrap_or_else(|e| e.into_inner());
        if let Some((prev_sig, written_at)) = last.as_ref() {
            let heartbeat_due = st.running && written_at.elapsed() >= Duration::from_secs(5);
            if prev_sig == &sig && !heartbeat_due {
                return;
            }
        }
    }

    let payload = serde_json::json!({
        "running": st.running,
        "connected": st.connected,
        "transmitting": st.transmitting,
        "volume": st.volume,
        "channel": settings.channel,
        "inputDevice": settings.input_device,
        "outputDevice": settings.output_device,
        "inputDevices": devices.input,
        "outputDevices": devices.output,
        "speakers": speakers,
        "updatedAt": now_ms(),
    });
    let text = payload.to_string();
    let path = crate::get_companion_data_dir().join(STATE_FILE);
    let tmp = path.with_extension("json.tmp");
    if std::fs::write(&tmp, &text).is_ok() && std::fs::rename(&tmp, &path).is_ok() {
        *LAST_SIG.lock().unwrap_or_else(|e| e.into_inner()) = Some((sig, Instant::now()));
    }
}

fn apply_command(cmd: RadioCommand) {
    let mut settings = load_settings();

    let mut needs_restart = false;
    let mut channel_switched: Option<String> = None;
    let mut settings_changed = false;

    if let Some(channel) = cmd.channel {
        if !channel.trim().is_empty() && channel != settings.channel {
            settings.channel = channel.clone();
            settings_changed = true;
            channel_switched = Some(channel);
        }
    }
    if let Some(device) = cmd.input_device {
        if device != settings.input_device {
            settings.input_device = device;
            settings_changed = true;
            needs_restart = true;
        }
    }
    if let Some(device) = cmd.output_device {
        if device != settings.output_device {
            settings.output_device = device;
            settings_changed = true;
            needs_restart = true;
        }
    }
    if let Some(volume) = cmd.volume {
        let volume = volume.clamp(0.0, 1.0);
        if (volume - settings.volume).abs() > 0.001 {
            settings.volume = volume;
            settings_changed = true;
            set_volume(volume);
        }
    }
    if settings_changed {
        let _ = save_settings(&settings);
    }

    if let Some(down) = cmd.ptt_down {
        set_ptt(down);
    }

    let running = status().running;
    match cmd.running {
        Some(true) if !running || needs_restart => {
            let _ = start(&settings);
            if !settings.enabled {
                let mut s = settings.clone();
                s.enabled = true;
                let _ = save_settings(&s);
            }
        }
        Some(false) => stop(),
        _ => {
            if needs_restart && running {
                let _ = start(&settings);
            } else if let Some(ch) = channel_switched {
                if running && !switch_channel(&ch) {
                    let _ = start(&settings);
                }
            }
        }
    }
}

fn command_loop() {
    let path = crate::get_companion_data_dir().join(COMMAND_FILE);
    let mut last_sig: Option<(u64, u64)> = None;

    loop {
        std::thread::sleep(Duration::from_millis(50));
        let meta = match std::fs::metadata(&path) {
            Ok(m) => m,
            Err(_) => continue,
        };
        let mtime = meta
            .modified()
            .ok()
            .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0);
        let sig = (mtime, meta.len());
        if last_sig == Some(sig) {
            continue;
        }
        last_sig = Some(sig);

        let text = std::fs::read_to_string(&path).unwrap_or_default();
        if let Ok(cmd) = serde_json::from_str::<RadioCommand>(&text) {
            apply_command(cmd);
        }
    }
}

pub fn start_ipc_bridge() {
    static STARTED: OnceLock<()> = OnceLock::new();
    if STARTED.set(()).is_err() {
        return;
    }

    std::thread::Builder::new()
        .name("nismara-radio-ipc".into())
        .spawn(command_loop)
        .ok();
    std::thread::Builder::new()
        .name("nismara-radio-state".into())
        .spawn(|| loop {
            write_state_file();
            std::thread::sleep(Duration::from_millis(500));
        })
        .ok();

    // Watchdog: the radio only lives while the game runs. If the game was
    // closed without a clean plugin shutdown (crash, kill), disconnect here.
    std::thread::Builder::new()
        .name("nismara-radio-watchdog".into())
        .spawn(|| {
            let mut missing_since: Option<std::time::Instant> = None;
            loop {
                std::thread::sleep(Duration::from_secs(5));
                let game_running =
                    crate::is_process_running("eurotrucks2") || crate::is_process_running("amtrucks");
                if game_running || !status().running {
                    missing_since = None;
                    continue;
                }
                let since = *missing_since.get_or_insert_with(std::time::Instant::now);
                if since.elapsed() >= Duration::from_secs(15) {
                    stop();
                    missing_since = None;
                    crate::companion_log(
                        "INFO ",
                        "[RADIO] Game closed, radio disconnected automatically.",
                    );
                }
            }
        })
        .ok();
}

// ============================================================================
// Tauri commands
// ============================================================================

#[tauri::command]
pub fn get_radio_settings() -> RadioSettings {
    load_settings()
}

#[tauri::command]
pub fn save_radio_settings(settings: RadioSettings) -> Result<RadioSettings, String> {
    let mut s = settings;
    s.volume = s.volume.clamp(0.0, 1.0);
    save_settings(&s)?;
    set_volume(s.volume);
    Ok(s)
}

#[tauri::command]
pub fn list_audio_devices() -> AudioDeviceList {
    collect_audio_devices()
}

#[tauri::command]
pub fn start_radio() -> Result<RadioStatus, String> {
    let settings = load_settings();
    start(&settings)?;
    Ok(status())
}

#[tauri::command]
pub fn stop_radio() -> RadioStatus {
    stop();
    status()
}

#[tauri::command]
pub fn set_radio_ptt(down: bool) -> RadioStatus {
    set_ptt(down);
    status()
}

#[tauri::command]
pub fn set_radio_volume(volume: f32) -> Result<RadioSettings, String> {
    let mut settings = load_settings();
    settings.volume = volume.clamp(0.0, 1.0);
    save_settings(&settings)?;
    set_volume(settings.volume);
    Ok(settings)
}
