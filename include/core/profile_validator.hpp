#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace nismara::core {

struct HardcoreProfileStatus {
    bool scanned{false};

    // 9 Required Profile & Game Settings (8 for Coach / Road Trip, 9 for Truck)
    bool traffic_ok{false};            // g_traffic >= 1.0
    bool fatigue_ok{false};            // g_fatigue == 1
    bool police_ok{false};             // g_police == 1
    bool parking_ok{false};            // g_parking_difficulty == 2 (Skilled)
    bool road_events_ok{false};        // g_road_events >= 0.10
    bool rain_prob_ok{false};          // g_bad_weather_factor >= 0.10 || g_rain_prob >= 0.10
    bool advanced_coupling_ok{false};  // g_trailer_advanced_coupling == 1 (Truck only)
    bool fuel_simulation_ok{false};    // g_fuel_simulation == 1
    bool air_brake_ok{false};          // g_hardcore_simulation == 1 (Air Brakes Simulation)

    // Raw Values parsed from config.cfg / config_local.cfg / game.log.txt
    float traffic_val{1.0f};
    int fatigue_val{0};
    int police_val{0};
    int parking_val{0};
    float road_events_val{0.0f};
    float rain_prob_val{0.0f};
    int advanced_coupling_val{0};
    int fuel_simulation_val{0};
    int air_brake_val{0};

    // Forbidden Mods Detection
    bool has_forbidden_mods{false};
    std::vector<std::string> forbidden_mods{};

    // Detected map mod identity (empty when no map mod is mounted)
    std::string detected_map_id{};
    std::string detected_map_name{};

    // Diagnostic path of the active profile's config_local.cfg read during scan
    std::string active_config_local_path{};

    bool AllSettingsValid(bool no_trailer_mode = false) const {
        return traffic_ok && fatigue_ok && police_ok && parking_ok &&
               road_events_ok && rain_prob_ok &&
               (no_trailer_mode || advanced_coupling_ok) &&
               fuel_simulation_ok && air_brake_ok && !has_forbidden_mods;
    }

    std::string GetSummaryReason(bool no_trailer_mode = false) const {
        std::vector<std::string> issues;
        if (has_forbidden_mods) issues.push_back("Mod terlarang aktif");
        if (!traffic_ok) issues.push_back("Lalu Lintas AI mati");
        if (!fatigue_ok) issues.push_back("Simulasi Kelelahan mati");
        if (!police_ok) issues.push_back("Tilang Polisi mati");
        if (!parking_ok) issues.push_back("Parkir belum Skilled");
        if (!road_events_ok) issues.push_back("Kejadian Jalan < 10%");
        if (!rain_prob_ok) issues.push_back("Peluang Hujan < 10%");
        if (!no_trailer_mode && !advanced_coupling_ok) issues.push_back("Pemasangan Trailer Lanjutan mati");
        if (!fuel_simulation_ok) issues.push_back("Konsumsi BBM Realistis mati");
        if (!air_brake_ok) issues.push_back("Simulasi Rem Angin mati");

        if (issues.empty()) {
            return "Semua pengaturan Hardcore terpenuhi";
        }
        std::string out;
        for (size_t i = 0; i < issues.size(); ++i) {
            if (i > 0) out += ", ";
            out += issues[i];
        }
        return out;
    }
};

class ProfileValidator {
public:
    /**
     * @brief Scans game documents directory (Documents/<Game>/) for config.cfg,
     *        active profile config_local.cfg (profiles & steam_profiles), and game.log.txt
     *        to validate the hardcore simulation settings and detect forbidden mods.
     */
    static HardcoreProfileStatus ScanProfileSettings(const std::filesystem::path& game_dir);

    /**
     * @brief Lightweight change signature combining last_write_time and file size of
     *        config.cfg, game.log.txt, and the most recently modified profile config_local.cfg.
     */
    static uint64_t GetWatchedConfigSignature(const std::filesystem::path& game_dir);
};

} // namespace nismara::core

