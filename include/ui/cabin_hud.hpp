#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>

namespace nismara::ui {

struct CabinHudComponents {
    // Truck & Powertrain
    bool truck_brand_model{false};
    bool truck_fleet_or_plate{true};
    bool truck_odometer{false};
    bool truck_damage{true};
    bool truck_gear{true};
    bool truck_speed{true};
    bool truck_cruise_control{true};
    bool truck_rpm{false};
    bool truck_rpm_bar{false};
    bool truck_retarder{false};
    bool truck_air_pressure{false};
    bool truck_lift_axle{false};

    // Fuel & Indicators
    bool fuel_section{true};
    bool fuel_volume{true};
    bool fuel_range{true};
    bool indicators_section{false};

    // Trailer
    bool trailer_damage{true};
    bool trailer_lift_axle{false};

    // Job & Nismara Status
    bool job_info{true};
    bool job_tracked_id{false};
    bool job_miles_type{true};
    bool job_miles_blink{true};
    bool job_driving_style{true};
    bool job_hardcore_badge{true};
    bool job_cargo{true};
    bool job_cargo_mass{true};
    bool job_cargo_price{true};
    bool job_cargo_damage{true};
    bool job_route{true};
    bool job_logged_distance{true};
    bool job_delivery_remaining{false};
    bool job_fuel_economy{false};

    // Navigation & Rest
    bool nav_section{true};
    bool nav_remaining_distance{true};
    bool nav_remaining_time{false};
    bool nav_real_eta{true};
    bool nav_speed_limit{true};
    bool rest_game_time{false};
    bool rest_real_time{true};

    // Other Components
    bool mp_server{true};
    bool recording_status{true};
    bool radio_status{true};
    bool real_clock{true};
    bool game_clock{false};
};

struct CabinHudSettings {
    int version{1};
    bool enabled{true};
    std::string layout{"full_top"}; // "full_top" | "full_bottom" | "horizontal" | "vertical"
    std::string bar_align{"center"}; // "center" | "spread" | "left" (for full_top / full_bottom)
    std::string theme{"nismara_dark"};
    std::string bg_color{"#090D16"};
    std::string text_color{"#F8FAFC"};
    std::string accent_color{"#38BDF8"};
    int opacity{78};        // 20..100 (%)
    float scale{1.0f};      // 0.70..1.50
    int box_width{0};       // 0 = Auto-fit, or custom px width (220..1600) for boxed modes
    float pos_x{0.5f};      // Normalized screen X (0.0..1.0)
    float pos_y{0.015f};    // Normalized screen Y (0.0..1.0)
    int toggle_hotkey_vk{0x41}; // Default: Alt + A (0x41 = 'A')
    int toggle_hotkey_mod{2};   // Bitmask: 1=Ctrl, 2=Alt, 4=Shift
    int edit_hotkey_vk{0x41};   // Default: Alt + Shift + A
    int edit_hotkey_mod{6};     // 2 (Alt) | 4 (Shift)
    bool show_section_titles{true};
    bool speed_limit_alert_enabled{false};
    int speed_limit_tolerance_kmh{5};
    CabinHudComponents components{};
};

/**
 * @brief Ultra-lightweight native Dear ImGui in-cabin telemetry HUD overlay.
 *        Renders strictly inside active truck cabin sessions without activating
 *        Ultralight WebKit, hot-reloads `data/hud_settings.json`, and supports
 *        in-game drag-to-reposition edit mode.
 */
class CabinHud {
public:
    static CabinHud& Instance();

    CabinHud(const CabinHud&) = delete;
    CabinHud& operator=(const CabinHud&) = delete;

    bool Load();
    bool ReloadIfModified();
    bool Save() const;

    CabinHudSettings GetSettings() const;

    bool IsEnabled() const;
    void SetEnabled(bool enabled, bool persist = true);
    void ToggleEnabled();

    bool IsEditMode() const noexcept { return edit_mode_.load(); }
    void SetEditMode(bool edit);
    void ToggleEditMode();

    bool ShouldRender() const;

    void Render();

    static std::filesystem::path GetSettingsFilePath();

private:
    CabinHud() = default;
    ~CabinHud() = default;

    bool LoadFromDiskLocked();
    bool SaveLocked() const;

    mutable std::mutex mutex_;
    CabinHudSettings settings_{};
    bool loaded_{false};
    std::filesystem::file_time_type last_mtime_{};
    bool has_last_mtime_{false};

    std::atomic<bool> edit_mode_{false};
    uint64_t last_sound_alert_tick_ms_{0};
    float last_highway_scale_{0.0f};
};

} // namespace nismara::ui
