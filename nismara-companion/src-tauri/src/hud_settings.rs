//! Persistent configuration store for the Nismara In-Cabin Telemetry HUD (`data/hud_settings.json`).
//! Shared atomically between Nismara Companion (Rust/React) and `NismaraTracker.dll` (C++20).

use std::fs;
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

const HUD_SETTINGS_FILENAME: &str = "hud_settings.json";

fn default_true() -> bool {
    true
}
fn default_version() -> i32 {
    1
}
fn default_layout() -> String {
    "full_top".to_string()
}
fn default_bar_align() -> String {
    "center".to_string()
}
fn default_theme() -> String {
    "nismara_dark".to_string()
}
fn default_bg_color() -> String {
    "#090D16".to_string()
}
fn default_text_color() -> String {
    "#F8FAFC".to_string()
}
fn default_accent_color() -> String {
    "#38BDF8".to_string()
}
fn default_opacity() -> i32 {
    78
}
fn default_scale() -> f32 {
    1.0
}
fn default_pos_x() -> f32 {
    0.5
}
fn default_pos_y() -> f32 {
    0.015
}
fn default_toggle_vk() -> i32 {
    0x41 // 'A'
}
fn default_toggle_mod() -> i32 {
    2 // Alt
}
fn default_edit_vk() -> i32 {
    0x41 // 'A'
}
fn default_edit_mod() -> i32 {
    6 // Alt + Shift
}
fn default_speed_tolerance() -> i32 {
    5
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct HudComponents {
    #[serde(default)]
    pub truck_brand_model: bool,
    #[serde(default = "default_true")]
    pub truck_fleet_or_plate: bool,
    #[serde(default)]
    pub truck_odometer: bool,
    #[serde(default = "default_true")]
    pub truck_damage: bool,
    #[serde(default = "default_true")]
    pub truck_gear: bool,
    #[serde(default = "default_true")]
    pub truck_speed: bool,
    #[serde(default = "default_true")]
    pub truck_cruise_control: bool,
    #[serde(default)]
    pub truck_rpm: bool,
    #[serde(default)]
    pub truck_rpm_bar: bool,
    #[serde(default)]
    pub truck_retarder: bool,
    #[serde(default)]
    pub truck_air_pressure: bool,
    #[serde(default)]
    pub truck_lift_axle: bool,

    #[serde(default = "default_true")]
    pub fuel_section: bool,
    #[serde(default = "default_true")]
    pub fuel_volume: bool,
    #[serde(default = "default_true")]
    pub fuel_range: bool,
    #[serde(default)]
    pub indicators_section: bool,

    #[serde(default = "default_true")]
    pub trailer_damage: bool,
    #[serde(default)]
    pub trailer_lift_axle: bool,

    #[serde(default = "default_true")]
    pub job_info: bool,
    #[serde(default)]
    pub job_tracked_id: bool,
    #[serde(default = "default_true")]
    pub job_miles_type: bool,
    #[serde(default = "default_true")]
    pub job_miles_blink: bool,
    #[serde(default = "default_true")]
    pub job_driving_style: bool,
    #[serde(default = "default_true")]
    pub job_hardcore_badge: bool,
    #[serde(default = "default_true")]
    pub job_cargo: bool,
    #[serde(default = "default_true")]
    pub job_cargo_mass: bool,
    #[serde(default = "default_true")]
    pub job_cargo_price: bool,
    #[serde(default = "default_true")]
    pub job_cargo_damage: bool,
    #[serde(default = "default_true")]
    pub job_route: bool,
    #[serde(default = "default_true")]
    pub job_logged_distance: bool,
    #[serde(default)]
    pub job_delivery_remaining: bool,
    #[serde(default)]
    pub job_fuel_economy: bool,

    #[serde(default = "default_true")]
    pub nav_section: bool,
    #[serde(default = "default_true")]
    pub nav_remaining_distance: bool,
    #[serde(default)]
    pub nav_remaining_time: bool,
    #[serde(default = "default_true")]
    pub nav_real_eta: bool,
    #[serde(default = "default_true")]
    pub nav_speed_limit: bool,
    #[serde(default)]
    pub rest_game_time: bool,
    #[serde(default = "default_true")]
    pub rest_real_time: bool,

    #[serde(default = "default_true")]
    pub mp_server: bool,
    #[serde(default = "default_true")]
    pub recording_status: bool,
    #[serde(default = "default_true")]
    pub radio_status: bool,
    #[serde(default = "default_true")]
    pub real_clock: bool,
    #[serde(default)]
    pub game_clock: bool,
}

impl Default for HudComponents {
    fn default() -> Self {
        Self {
            truck_brand_model: false,
            truck_fleet_or_plate: true,
            truck_odometer: false,
            truck_damage: true,
            truck_gear: true,
            truck_speed: true,
            truck_cruise_control: true,
            truck_rpm: false,
            truck_rpm_bar: false,
            truck_retarder: false,
            truck_air_pressure: false,
            truck_lift_axle: false,
            fuel_section: true,
            fuel_volume: true,
            fuel_range: true,
            indicators_section: false,
            trailer_damage: true,
            trailer_lift_axle: false,
            job_info: true,
            job_tracked_id: false,
            job_miles_type: true,
            job_miles_blink: true,
            job_driving_style: true,
            job_hardcore_badge: true,
            job_cargo: true,
            job_cargo_mass: true,
            job_cargo_price: true,
            job_cargo_damage: true,
            job_route: true,
            job_logged_distance: true,
            job_delivery_remaining: false,
            job_fuel_economy: false,
            nav_section: true,
            nav_remaining_distance: true,
            nav_remaining_time: false,
            nav_real_eta: true,
            nav_speed_limit: true,
            rest_game_time: false,
            rest_real_time: true,
            mp_server: true,
            recording_status: true,
            radio_status: true,
            real_clock: true,
            game_clock: false,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
#[serde(rename_all = "camelCase")]
pub struct HudSettings {
    #[serde(default = "default_version")]
    pub version: i32,
    #[serde(default = "default_true")]
    pub enabled: bool,
    #[serde(default = "default_layout")]
    pub layout: String,
    #[serde(default = "default_bar_align")]
    pub bar_align: String,
    #[serde(default = "default_theme")]
    pub theme: String,
    #[serde(default = "default_bg_color")]
    pub bg_color: String,
    #[serde(default = "default_text_color")]
    pub text_color: String,
    #[serde(default = "default_accent_color")]
    pub accent_color: String,
    #[serde(default = "default_opacity")]
    pub opacity: i32,
    #[serde(default = "default_scale")]
    pub scale: f32,
    #[serde(default)]
    pub box_width: i32,
    #[serde(default = "default_pos_x")]
    pub pos_x: f32,
    #[serde(default = "default_pos_y")]
    pub pos_y: f32,
    #[serde(default = "default_toggle_vk")]
    pub toggle_hotkey_vk: i32,
    #[serde(default = "default_toggle_mod")]
    pub toggle_hotkey_mod: i32,
    #[serde(default = "default_edit_vk")]
    pub edit_hotkey_vk: i32,
    #[serde(default = "default_edit_mod")]
    pub edit_hotkey_mod: i32,
    #[serde(default = "default_true")]
    pub show_section_titles: bool,
    #[serde(default)]
    pub speed_limit_alert_enabled: bool,
    #[serde(default = "default_speed_tolerance")]
    pub speed_limit_tolerance_kmh: i32,
    #[serde(default)]
    pub components: HudComponents,
}

impl Default for HudSettings {
    fn default() -> Self {
        Self {
            version: default_version(),
            enabled: true,
            layout: default_layout(),
            bar_align: default_bar_align(),
            theme: default_theme(),
            bg_color: default_bg_color(),
            text_color: default_text_color(),
            accent_color: default_accent_color(),
            opacity: default_opacity(),
            scale: default_scale(),
            box_width: 0,
            pos_x: default_pos_x(),
            pos_y: default_pos_y(),
            toggle_hotkey_vk: default_toggle_vk(),
            toggle_hotkey_mod: default_toggle_mod(),
            edit_hotkey_vk: default_edit_vk(),
            edit_hotkey_mod: default_edit_mod(),
            show_section_titles: true,
            speed_limit_alert_enabled: false,
            speed_limit_tolerance_kmh: default_speed_tolerance(),
            components: HudComponents::default(),
        }
    }
}

fn sanitize_hex_color(raw: &str, fallback: &str) -> String {
    let t = raw.trim();
    if t.len() == 7 && t.starts_with('#') && t[1..].chars().all(|c| c.is_ascii_hexdigit()) {
        t.to_uppercase()
    } else {
        fallback.to_string()
    }
}

pub fn sanitize_settings(mut s: HudSettings) -> HudSettings {
    s.version = 1;
    if !matches!(
        s.layout.as_str(),
        "full_top" | "full_bottom" | "horizontal" | "vertical"
    ) {
        s.layout = "full_top".to_string();
    }
    if !matches!(s.bar_align.as_str(), "center" | "spread" | "left") {
        s.bar_align = "center".to_string();
    }
    s.bg_color = sanitize_hex_color(&s.bg_color, "#090D16");
    s.text_color = sanitize_hex_color(&s.text_color, "#F8FAFC");
    s.accent_color = sanitize_hex_color(&s.accent_color, "#38BDF8");
    s.opacity = s.opacity.clamp(20, 100);
    s.scale = if s.scale.is_finite() {
        (s.scale.clamp(0.70, 1.50) * 100.0).round() / 100.0
    } else {
        1.0
    };
    s.box_width = if s.box_width <= 0 {
        0
    } else {
        s.box_width.clamp(220, 1800)
    };
    s.pos_x = if s.pos_x.is_finite() {
        s.pos_x.clamp(0.0, 1.0)
    } else {
        0.5
    };
    s.pos_y = if s.pos_y.is_finite() {
        s.pos_y.clamp(0.0, 1.0)
    } else {
        0.015
    };
    s.toggle_hotkey_mod &= 7;
    s.edit_hotkey_mod &= 7;
    s.speed_limit_tolerance_kmh = s.speed_limit_tolerance_kmh.clamp(0, 40);
    s
}

fn settings_path_in(data_dir: &Path) -> PathBuf {
    data_dir.join(HUD_SETTINGS_FILENAME)
}

pub fn read_settings_from_dir(data_dir: &Path) -> HudSettings {
    let path = settings_path_in(data_dir);
    let Ok(raw) = fs::read_to_string(&path) else {
        return HudSettings::default();
    };
    serde_json::from_str::<HudSettings>(&raw)
        .map(sanitize_settings)
        .unwrap_or_default()
}

pub fn write_settings_to_dir(data_dir: &Path, settings: HudSettings) -> Result<HudSettings, String> {
    let clean = sanitize_settings(settings);
    fs::create_dir_all(data_dir).map_err(|e| format!("Gagal membuat folder data: {e}"))?;
    let target = settings_path_in(data_dir);
    let tmp = data_dir.join(format!("{HUD_SETTINGS_FILENAME}.tmp"));
    let json_text = serde_json::to_string_pretty(&clean)
        .map_err(|e| format!("Gagal menyusun pengaturan HUD: {e}"))?;
    fs::write(&tmp, json_text).map_err(|e| format!("Gagal menulis file sementara HUD: {e}"))?;
    fs::rename(&tmp, &target).map_err(|e| {
        let _ = fs::remove_file(&tmp);
        format!("Gagal menyimpan pengaturan HUD: {e}")
    })?;
    Ok(clean)
}

#[tauri::command]
pub fn get_hud_settings() -> HudSettings {
    let data_dir = crate::get_companion_data_dir();
    read_settings_from_dir(&data_dir)
}

#[tauri::command]
pub fn save_hud_settings(settings: HudSettings) -> Result<HudSettings, String> {
    let data_dir = crate::get_companion_data_dir();
    write_settings_to_dir(&data_dir, settings)
}

#[tauri::command]
pub fn reset_hud_settings() -> Result<HudSettings, String> {
    let data_dir = crate::get_companion_data_dir();
    write_settings_to_dir(&data_dir, HudSettings::default())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hud_settings_roundtrip_and_sanitization() {
        let temp_dir = std::env::temp_dir().join(format!(
            "nismara_hud_test_{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&temp_dir);

        let mut custom = HudSettings::default();
        custom.layout = "full_bottom".to_string();
        custom.bar_align = "spread".to_string();
        custom.opacity = 180; // must clamp to 100
        custom.scale = 0.2;   // must clamp to 0.70
        custom.box_width = 9999; // must clamp to 1800
        custom.pos_x = 1.5;   // must clamp to 1.0
        custom.bg_color = "bad".to_string(); // must fallback
        custom.components.job_driving_style = true;
        custom.components.rest_real_time = true;

        let saved = write_settings_to_dir(&temp_dir, custom).expect("save hud settings");
        assert_eq!(saved.layout, "full_bottom");
        assert_eq!(saved.bar_align, "spread");
        assert_eq!(saved.opacity, 100);
        assert!((saved.scale - 0.70).abs() < 0.001);
        assert_eq!(saved.box_width, 1800);
        assert!((saved.pos_x - 1.0).abs() < 0.001);
        assert_eq!(saved.bg_color, "#090D16");
        assert_eq!(saved.toggle_hotkey_vk, 0x41);
        assert_eq!(saved.toggle_hotkey_mod, 2);

        let loaded = read_settings_from_dir(&temp_dir);
        assert_eq!(loaded, saved);
        let _ = fs::remove_dir_all(&temp_dir);
    }
}
