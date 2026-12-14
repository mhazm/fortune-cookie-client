#include "core/api_client.hpp"
#include "core/client_security.hpp"
#include "core/companion_gate.hpp"
#include "core/config_manager.hpp"
#include "core/discord_rpc.hpp"
#include "core/local_job_vault.hpp"
#include "core/logger.hpp"
#include "core/telemetry_state.hpp"
#include "ui/texture_manager.hpp"

#ifndef NISMARA_VERSION
#define NISMARA_VERSION "1.0.9-beta"
#endif

#include <windows.h>
#include <winhttp.h>
#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <vector>

namespace nismara::core {

namespace {

std::wstring Utf8ToWide(const std::string& str) {
    if (str.empty()) {
        return std::wstring();
    }
    const int size_needed = MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
    if (size_needed <= 0) {
        return std::wstring();
    }
    std::wstring result(static_cast<size_t>(size_needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), result.data(), size_needed);
    return result;
}

std::string GetLocalTimeString() {
    std::time_t now = std::time(nullptr);
    std::tm local_tm = {};
    localtime_s(&local_tm, &now);
    char buf[32] = {0};
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &local_tm);
    return buf;
}

void LogDebugToFile(const std::string& msg) {
    try {
        Logger::Instance().Info("API", msg);
    } catch (...) {}
}

std::string GuessExtensionFromUrl(const std::string& url) {
    const auto qpos = url.find('?');
    const std::string clean = (qpos == std::string::npos) ? url : url.substr(0, qpos);
    const auto dot = clean.find_last_of('.');
    if (dot != std::string::npos && clean.size() - dot <= 6) {
        std::string ext = clean.substr(dot);
        for (char& c : ext) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" || ext == ".bmp" || ext == ".gif") {
            return ext;
        }
    }
    return ".webp";
}

std::string SafeJsonString(const nlohmann::json& j, const char* key, const std::string& def = "") {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j[key];
    if (v.is_null()) return def;
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number()) return std::to_string(v.get<int64_t>());
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    return def;
}

double SafeJsonDouble(const nlohmann::json& j, const char* key, double def = 0.0) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j[key];
    if (v.is_null()) return def;
    if (v.is_number()) return v.get<double>();
    return def;
}

int32_t SafeJsonInt32(const nlohmann::json& j, const char* key, int32_t def = 0) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j[key];
    if (v.is_null()) return def;
    if (v.is_number_integer()) return v.get<int32_t>();
    if (v.is_number()) return static_cast<int32_t>(v.get<double>());
    return def;
}

int64_t SafeJsonInt64(const nlohmann::json& j, const char* key, int64_t def = 0) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j[key];
    if (v.is_null()) return def;
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_number()) return static_cast<int64_t>(v.get<double>());
    return def;
}

bool SafeJsonBool(const nlohmann::json& j, const char* key, bool def = false) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j[key];
    if (v.is_null()) return def;
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<int>() != 0;
    return def;
}

std::vector<JobIncidentEvent> DeserializeIncidentsJson(const nlohmann::json& arr) {
    std::vector<JobIncidentEvent> out;
    if (!arr.is_array()) return out;
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        JobIncidentEvent ev{};
        ev.event_type = SafeJsonString(item, "event_type", "");
        ev.created_at = SafeJsonString(item, "created_at", "");
        ev.x = SafeJsonInt32(item, "x", 0);
        ev.z = SafeJsonInt32(item, "z", 0);
        if (item.contains("attributes") && item["attributes"].is_object()) {
            const auto& attrs = item["attributes"];
            if (ev.event_type == "collision" && attrs.contains("damage") && attrs["damage"].is_object()) {
                const auto& dmg = attrs["damage"];
                ev.total_damage_diff = static_cast<float>(SafeJsonDouble(dmg, "totalDamageDifference", 0.0));
                ev.chassis_damage = static_cast<float>(SafeJsonDouble(dmg, "chassisDamage", 0.0));
                ev.trailers_damage = static_cast<float>(SafeJsonDouble(dmg, "trailersDamage", 0.0));
                ev.cargo_damage = static_cast<float>(SafeJsonDouble(dmg, "cargoDamage", 0.0));
            } else if (ev.event_type == "fined") {
                ev.offence = SafeJsonString(attrs, "offence", "police_fine");
                ev.fine_amount = SafeJsonInt64(attrs, "amount", 0);
            }
        }
        if (ev.event_type == "collision" || ev.event_type == "fined") {
            out.push_back(std::move(ev));
        }
    }
    return out;
}

nlohmann::json SerializeCoachStops(const std::vector<CoachStopInfo>& stops) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& st : stops) {
        nlohmann::json item = {
            {"progressive", st.progressive},
            {"isLastStop", st.is_last_stop},
            {"inGameId", st.in_game_id},
            {"name", st.name},
            {"type", st.type},
            {"typeName", st.type_name},
            {"passengersIn", st.passengers_in},
            {"passengersOut", st.passengers_out},
            {"drivenDistanceKm", std::round(st.driven_distance_km)},
            {"plannedDistanceKm", st.planned_distance_km},
            {"inGameTimeEnd", st.in_game_time_end > 0 ? nlohmann::json(st.in_game_time_end) : nlohmann::json(nullptr)},
            {"realTimeEnd", !st.real_time_end.empty() ? nlohmann::json(st.real_time_end) : nlohmann::json(nullptr)},
            {"departurePlanned", st.departure_planned > 0 ? nlohmann::json(st.departure_planned) : nlohmann::json(nullptr)},
            {"departureActual", st.departure_actual > 0 ? nlohmann::json(st.departure_actual) : nlohmann::json(nullptr)},
            {"arrivalPlanned", st.arrival_planned > 0 ? nlohmann::json(st.arrival_planned) : nlohmann::json(nullptr)},
            {"arrivalActual", st.arrival_actual > 0 ? nlohmann::json(st.arrival_actual) : nlohmann::json(nullptr)},
            {"delayMinutes", st.delay_minutes},
            {"onTime", st.on_time}
        };
        if (st.satisfaction_at_stop >= 0.0f) {
            item["satisfactionAtStop"] = st.satisfaction_at_stop;
        }
        arr.push_back(std::move(item));
    }
    return arr;
}

std::vector<CoachStopInfo> DeserializeCoachStops(const nlohmann::json& arr) {
    std::vector<CoachStopInfo> stops;
    if (!arr.is_array()) return stops;
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        CoachStopInfo st;
        st.progressive = static_cast<uint32_t>(SafeJsonInt32(item, "progressive", static_cast<int32_t>(stops.size())));
        st.is_last_stop = SafeJsonBool(item, "isLastStop", false);
        st.in_game_id = SafeJsonString(item, "inGameId", "");
        st.name = SafeJsonString(item, "name", "Stop");
        st.type = SafeJsonString(item, "type", "city");
        st.type_name = SafeJsonString(item, "typeName", "City");
        st.passengers_in = static_cast<uint32_t>(std::max(0, SafeJsonInt32(item, "passengersIn", 0)));
        st.passengers_out = static_cast<uint32_t>(std::max(0, SafeJsonInt32(item, "passengersOut", 0)));
        st.driven_distance_km = static_cast<float>(SafeJsonDouble(item, "drivenDistanceKm", 0.0));
        st.planned_distance_km = static_cast<uint32_t>(std::max(0, SafeJsonInt32(item, "plannedDistanceKm", 0)));
        st.in_game_time_end = SafeJsonInt64(item, "inGameTimeEnd", 0);
        st.real_time_end = SafeJsonString(item, "realTimeEnd", "");
        st.departure_planned = static_cast<uint32_t>(std::max(0, SafeJsonInt32(item, "departurePlanned", 0)));
        st.departure_actual = static_cast<uint32_t>(std::max(0, SafeJsonInt32(item, "departureActual", 0)));
        st.arrival_planned = static_cast<uint32_t>(std::max(0, SafeJsonInt32(item, "arrivalPlanned", 0)));
        st.arrival_actual = static_cast<uint32_t>(std::max(0, SafeJsonInt32(item, "arrivalActual", 0)));
        st.delay_minutes = SafeJsonInt32(item, "delayMinutes", 0);
        st.on_time = SafeJsonBool(item, "onTime", true);
        st.satisfaction_at_stop = static_cast<float>(SafeJsonDouble(item, "satisfactionAtStop", -1.0));
        stops.push_back(std::move(st));
    }
    return stops;
}

std::string ResolveActiveGameLabel(const std::string& hint_game_id = "") {
    std::string gid = hint_game_id;
    std::string gname;
    if (gid.empty()) {
        const auto snap = TelemetryState::Instance().GetSnapshot();
        gid = snap.game_id;
        gname = snap.game_name;
    }
    std::string low = gid;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (low == "amtrucks" || low == "ats" || low == "2") {
        return "American Truck Simulator";
    }
    if (low == "eut2" || low == "ets2" || low == "1") {
        return "Euro Truck Simulator 2";
    }
    return gname;
}

} // namespace

ApiClient& ApiClient::Instance() {
    static ApiClient instance;
    return instance;
}

void ApiClient::SetWallpaperStatus(const std::string& msg) {
    std::lock_guard<std::mutex> lock(status_mutex_);
    wallpaper_status_ = msg;
}

std::string ApiClient::GetWallpaperDownloadStatus() const {
    std::lock_guard<std::mutex> lock(status_mutex_);
    return wallpaper_status_;
}

void ApiClient::EnqueueTask(std::function<void()> fn) {
    if (shutting_down_.load() || !fn || !IsCompanionAppRunning()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        if (shutting_down_.load()) {
            return;
        }
        if (!task_worker_.joinable()) {
            task_worker_ = std::thread(&ApiClient::TaskWorkerLoop, this);
        }
        // Bound queue size safely so offline retries never grow unbounded in RAM
        if (task_queue_.size() < 64) {
            task_queue_.push_back(std::move(fn));
        }
    }
    queue_cv_.notify_one();
}

void ApiClient::EnqueueLiveTask(std::function<void()> fn) {
    if (shutting_down_.load() || !fn || !IsCompanionAppRunning()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(live_mutex_);
        if (shutting_down_.load()) {
            return;
        }
        if (!live_worker_.joinable()) {
            live_worker_ = std::thread(&ApiClient::LiveWorkerLoop, this);
        }
        // Keep only the freshest live GPS packet (drop stale ping if worker is busy)
        pending_live_task_ = std::move(fn);
    }
    live_cv_.notify_one();
}

void ApiClient::TaskWorkerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [this]() {
                return shutting_down_.load() || !task_queue_.empty();
            });
            if (shutting_down_.load() && task_queue_.empty()) {
                return;
            }
            task = std::move(task_queue_.front());
            task_queue_.pop_front();
        }
        try {
            if (task) {
                task();
            }
        } catch (...) {}
    }
}

void ApiClient::LiveWorkerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(live_mutex_);
            live_cv_.wait(lock, [this]() {
                return shutting_down_.load() || static_cast<bool>(pending_live_task_);
            });
            if (shutting_down_.load()) {
                return;
            }
            task = std::move(pending_live_task_);
            pending_live_task_ = nullptr;
        }
        try {
            if (task) {
                task();
            }
        } catch (...) {}
    }
}

void ApiClient::SyncAccountAsync() {
    if (shutting_down_.load() || !IsCompanionAppRunning() || is_syncing_.exchange(true)) {
        return;
    }

    const auto cfg = ConfigManager::Instance().GetConfig();
    const auto snap = TelemetryState::Instance().GetSnapshot();

    if (cfg.driver_token.empty()) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::InvalidToken;
            acc.status_message = "Driver Token is empty. Paste your token from Dashboard Settings.";
        });
        is_syncing_.store(false);
        return;
    }

    TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
        acc.status = AccountSyncStatus::Connecting;
        acc.status_message = "Menyinkronkan dengan Nismara Cloud...";
    });

    std::string base_url = cfg.api_base_url;
    std::string token = cfg.driver_token;
    std::string steam_id = cfg.steam_id;
    std::string game_id = snap.game_id;
    EnqueueTask([this, base_url = std::move(base_url), token = std::move(token), steam_id = std::move(steam_id), game_id = std::move(game_id)]() mutable {
        ExecuteSyncWorker(std::move(base_url), std::move(token), std::move(steam_id), std::move(game_id));
    });
}

void ApiClient::DownloadWallpaperFromUrlAsync(
    const std::string& url,
    bool apply_lockscreen,
    bool apply_homescreen) {
    if (shutting_down_.load() || is_downloading_wallpaper_.exchange(true)) {
        return;
    }

    if (url.empty()) {
        SetWallpaperStatus("Wallpaper URL is empty.");
        is_downloading_wallpaper_.store(false);
        return;
    }

    SetWallpaperStatus("Downloading wallpaper...");

    EnqueueTask([this, url, apply_lockscreen, apply_homescreen]() {
        ExecuteWallpaperDownloadWorker(url, apply_lockscreen, apply_homescreen);
    });
}

void ApiClient::DisconnectAccount() {
    TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
        acc = DriverAccountProfile{};
        acc.status = AccountSyncStatus::Disconnected;
        acc.status_message = "Account disconnected.";
    });
}

void ApiClient::Shutdown() {
    shutting_down_.store(true);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        task_queue_.clear();
    }
    queue_cv_.notify_all();
    {
        std::lock_guard<std::mutex> lock(live_mutex_);
        pending_live_task_ = nullptr;
    }
    live_cv_.notify_all();

    if (task_worker_.joinable()) {
        task_worker_.join();
    }
    if (live_worker_.joinable()) {
        live_worker_.join();
    }
}

void ApiClient::PostJobStartAsync(const JobStartRequest& req) {
    if (shutting_down_.load()) {
        return;
    }
    const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty()) {
        TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
            s.active_job_sync_status = "Not synced (No Token)";
        });
        return;
    }

    TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
        s.active_job_sync_status = "Registering job on server...";
    });

    nlohmann::json body = {
        {"clientJobUuid", req.client_job_uuid},
        {"gameId", req.game_id},
        {"gameMode", req.game_mode},
        {"marketType", req.market_type},
        {"jobCategory", req.job_category},
        {"coachRouteFingerprint", req.coach_route_fingerprint},
        {"totalPassengers", req.total_passengers},
        {"stops", SerializeCoachStops(req.stops)},
        {"sourceCity", req.source_city},
        {"destinationCity", req.destination_city},
        {"sourceCompany", req.source_company},
        {"sourceCompanyId", req.source_company_id},
        {"destinationCompany", req.destination_company},
        {"destinationCompanyId", req.destination_company_id},
        {"cargoId", req.cargo_id},
        {"cargoName", req.cargo_name},
        {"cargoMassTons", req.cargo_mass_tons},
        {"plannedDistanceKm", req.planned_distance_km},
        {"vehicleBrand", req.vehicle_brand},
        {"vehicleModel", req.vehicle_model},
        {"vehicleInGameId", req.vehicle_in_game_id},
        {"fleetNumber", req.fleet_number},
        {"hasForbiddenMods", req.has_forbidden_mods},
        {"forbiddenModsSummary", req.forbidden_mods_summary},
        {"hardcoreSettings", {
            {"trafficOk", req.hc_traffic_ok},
            {"fatigueOk", req.hc_fatigue_ok},
            {"policeOk", req.hc_police_ok},
            {"parkingOk", req.hc_parking_ok},
            {"roadEventsOk", req.hc_road_events_ok},
            {"rainProbOk", req.hc_rain_prob_ok},
            {"advancedCouplingOk", req.hc_advanced_coupling_ok},
            {"fuelSimOk", req.hc_fuel_simulation_ok},
            {"airBrakeOk", req.hc_air_brake_ok}
        }}
    };

    std::string payload = body.dump();
    EnqueueTask([this, payload = std::move(payload)]() mutable {
        ExecuteJobPostWorker("/api/tracker/jobs/start", std::move(payload), "start");
    });
}

void ApiClient::PostJobCompleteAsync(const JobCompleteRequest& req) {
    if (shutting_down_.load()) {
        return;
    }
    const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty()) {
        TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
            s.active_job_sync_status = "Not synced (No Token)";
        });
        return;
    }

    TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
        s.active_job_sync_status = "Submitting delivery paycheck...";
    });

    nlohmann::json fines_arr = nlohmann::json::array();
    for (const auto& f : req.fines) {
        fines_arr.push_back({
            {"offence", f.first},
            {"amount", f.second}
        });
    }

    nlohmann::json body = {
        {"jobId", req.job_id},
        {"gameId", req.game_id},
        {"gameMode", req.game_mode},
        {"jobCategory", req.job_category},
        {"totalPassengers", req.total_passengers},
        {"stops", SerializeCoachStops(req.stops)},
        {"passengerSatisfaction", req.passenger_satisfaction},
        {"minPassengerSatisfaction", req.min_passenger_satisfaction},
        {"averageSpeedKmh", req.average_speed_kmh},
        {"speedCompliance", {
            {"sustainedRaceMiles", req.sustained_race_miles},
            {"sustainedInvalidStats", req.sustained_invalid_stats},
            {"maxContinuousOverspeedSec", req.max_continuous_overspeed_sec},
            {"maxContinuousInvalidSec", req.max_continuous_invalid_sec},
            {"speedGraceWindowSec", req.speed_grace_window_sec},
            {"invalidGraceWindowSec", req.invalid_grace_window_sec}
        }},
        {"comfort", {
            {"comfortScore", req.comfort_score},
            {"maxLateralG", req.max_lateral_g},
            {"maxBrakingG", req.max_braking_g},
            {"harshBrakingCount", req.harsh_braking_count},
            {"sharpTurnCount", req.sharp_turn_count},
            {"hardAccelCount", req.hard_accel_count}
        }},
        {"distanceKm", req.distance_km},
        {"durationSeconds", req.duration_seconds},
        {"fuelUsedL", req.fuel_used_liters},
        {"maxSpeedKmh", req.max_speed_kmh},
        {"vehicleDamagePct", req.vehicle_damage_pct},
        {"trailerDamagePct", req.trailer_damage_pct},
        {"cargoDamagePct", req.cargo_damage_pct},
        {"inGameRevenue", req.in_game_revenue},
        {"isHardcore", req.is_hardcore},
        {"hardcoreRating", req.hardcore_rating},
        {"isHardcoreEligible", req.is_hardcore_eligible},
        {"isHardcoreEligibleAtStart", req.is_hardcore_eligible_at_start},
        {"hardcoreDisqualifiedDuringTrip", req.hardcore_disqualified_during_trip},
        {"hardcoreMidTripReason", req.hardcore_mid_trip_reason},
        {"speedingSeconds", req.speeding_seconds},
        {"restOverdueMinutes", req.rest_overdue_minutes},
        {"isLate", req.is_late},
        {"autoParkUsed", req.auto_park_used},
        {"warpDetected", req.warp_detected},
        {"hasForbiddenMods", req.has_forbidden_mods},
        {"forbiddenModsSummary", req.forbidden_mods_summary},
        {"hardcoreSettings", {
            {"trafficOk", req.hc_traffic_ok},
            {"fatigueOk", req.hc_fatigue_ok},
            {"policeOk", req.hc_police_ok},
            {"parkingOk", req.hc_parking_ok},
            {"roadEventsOk", req.hc_road_events_ok},
            {"rainProbOk", req.hc_rain_prob_ok},
            {"advancedCouplingOk", req.hc_advanced_coupling_ok},
            {"fuelSimOk", req.hc_fuel_simulation_ok},
            {"airBrakeOk", req.hc_air_brake_ok}
        }},
        {"vehicleInGameId", req.vehicle_in_game_id},
        {"fleetNumber", req.fleet_number},
        {"fines", fines_arr}
    };

    if (!req.route_path.empty()) {
        auto pts_arr = nlohmann::json::array();
        for (const auto& pt : req.route_path) {
            pts_arr.push_back({
                {"x", pt.x},
                {"z", pt.z},
                {"spd", pt.spd}
            });
        }
        body["routePath"] = pts_arr;
    }

    std::string payload = body.dump();
    EnqueueTask([this, payload = std::move(payload)]() mutable {
        ExecuteJobPostWorker("/api/tracker/jobs/complete", std::move(payload), "complete");
    });
}

void ApiClient::PostJobCancelAsync(const JobCancelRequest& req) {
    if (shutting_down_.load()) {
        return;
    }
    const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty()) {
        return;
    }

    TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
        s.active_job_sync_status = "Recording job cancellation...";
    });

    nlohmann::json body = {
        {"jobId", req.job_id},
        {"gameId", req.game_id}
    };

    std::string payload = body.dump();
    EnqueueTask([this, payload = std::move(payload)]() mutable {
        ExecuteJobPostWorker("/api/tracker/jobs/cancel", std::move(payload), "cancel");
    });
}

void ApiClient::PostJobCheckpointAsync(const JobCheckpointRequest& req) {
    if (shutting_down_.load() || is_checkpointing_.load()) {
        return;
    }
    const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty() || req.job_id.empty()) {
        return;
    }

    nlohmann::json body = {
        {"jobId", req.job_id},
        {"gameId", req.game_id},
        {"jobCategory", req.job_category},
        {"currentStage", req.current_stage},
        {"stops", SerializeCoachStops(req.stops)},
        {"passengerSatisfaction", req.passenger_satisfaction},
        {"minPassengerSatisfaction", req.min_passenger_satisfaction},
        {"averageSpeedKmh", req.average_speed_kmh},
        {"speedCompliance", {
            {"sustainedRaceMiles", req.sustained_race_miles},
            {"sustainedInvalidStats", req.sustained_invalid_stats},
            {"maxContinuousOverspeedSec", req.max_continuous_overspeed_sec},
            {"maxContinuousInvalidSec", req.max_continuous_invalid_sec}
        }},
        {"comfort", {
            {"comfortScore", req.comfort_score},
            {"maxLateralG", req.max_lateral_g},
            {"maxBrakingG", req.max_braking_g},
            {"harshBrakingCount", req.harsh_braking_count},
            {"sharpTurnCount", req.sharp_turn_count},
            {"hardAccelCount", req.hard_accel_count}
        }},
        {"drivenDistanceKm", req.driven_distance_km},
        {"fuelUsedLiters", req.fuel_used_liters},
        {"maxSpeedKmh", req.max_speed_kmh},
        {"accumVehicleDamage", req.accum_vehicle_damage},
        {"accumTrailerDamage", req.accum_trailer_damage},
        {"accumCargoDamage", req.accum_cargo_damage},
        {"durationSeconds", req.duration_seconds},
        {"lastPosX", req.last_pos_x},
        {"lastPosY", req.last_pos_y},
        {"lastPosZ", req.last_pos_z},
        {"hardcoreDisqualified", req.hardcore_disqualified},
        {"hardcoreDisqualifyReason", req.hardcore_disqualify_reason}
    };

    auto fines_arr = nlohmann::json::array();
    for (const auto& [off, amt] : req.fines) {
        fines_arr.push_back({
            {"offence", off},
            {"amount", amt}
        });
    }
    body["fines"] = fines_arr;

    if (!req.new_route_points.empty()) {
        auto pts_arr = nlohmann::json::array();
        for (const auto& pt : req.new_route_points) {
            pts_arr.push_back({
                {"x", pt.x},
                {"z", pt.z},
                {"spd", pt.spd}
            });
        }
        body["newRoutePoints"] = pts_arr;
    }

    is_checkpointing_.store(true);
    std::string payload = body.dump();
    EnqueueTask([this, payload = std::move(payload)]() mutable {
        ExecuteJobCheckpointWorker("/api/tracker/jobs/checkpoint", std::move(payload));
    });
}

void ApiClient::PostLiveTelemetryAsync(const LiveTelemetryRequest& req) {
    if (shutting_down_.load() || is_posting_live_.load()) {
        return;
    }
    const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty()) {
        return;
    }

    nlohmann::json body = {
        {"gameId", req.game_id},
        {"mapId", req.map_id},
        {"mapName", req.map_name},
        {"jobId", req.job_id},
        {"fleetNumber", req.fleet_number},
        {"jobCategory", req.job_category},
        {"vehicleType", req.vehicle_type},
        {"passengerSatisfaction", req.passenger_satisfaction},
        {"x", req.x},
        {"y", req.y},
        {"z", req.z},
        {"speed", req.speed},
        {"heading", req.heading},
        {"gear", req.gear},
        {"drivenDistanceKm", req.driven_distance_km},
        {"isPaused", req.is_paused},
        {"serverType", req.server_type},
        {"serverName", req.server_name},
        {"sourceCity", req.source_city},
        {"destinationCity", req.destination_city},
        {"cargoName", req.cargo_name},
        {"plannedDistanceKm", req.planned_distance_km},
        {"remainingDistanceKm", req.remaining_distance_km}
    };

    is_posting_live_.store(true);
    std::string payload = body.dump();
    EnqueueLiveTask([this, payload = std::move(payload)]() mutable {
        ExecuteLiveTelemetryWorker("/api/tracker/telemetry/live", std::move(payload));
    });
}

void ApiClient::EmergencyFlushCheckpoint() {
    try {
        if (!IsCompanionAppRunning()) {
            return;
        }
        const auto snap = TelemetryState::Instance().GetSnapshot();
        if (!snap.job_active && !LocalJobVault::Instance().HasActiveJob()) {
            return;
        }
        const auto cfg = ConfigManager::Instance().GetConfig();
        if (cfg.driver_token.empty()) {
            return;
        }
        std::string fleet_number;
        const auto acc = TelemetryState::Instance().GetDriverAccount();
        if (acc.active_fleet_index >= 0 &&
            static_cast<size_t>(acc.active_fleet_index) < acc.fleets.size()) {
            fleet_number = acc.fleets[static_cast<size_t>(acc.active_fleet_index)].fleet_number;
        }
        std::string game_mode = "sp";
        if (snap.server_mode == "TruckersMP") game_mode = "truckersmp";
        else if (snap.server_mode == "HaulMP") game_mode = "haulmp";
        else if (snap.server_mode == "SCS Convoy") game_mode = "convoy";

        // Fast ~1ms atomic local black-box flush (works 100% offline & crash-safe)
        LocalJobVault::Instance().AppendCheckpoint(snap, cfg.driver_token, fleet_number, game_mode);
    } catch (...) {}
}

void ApiClient::FlushPendingOutboxAsync() {
    if (shutting_down_.load() || !IsCompanionAppRunning() || is_flushing_outbox_.load()) {
        return;
    }
    const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty()) {
        return;
    }
    const int32_t pending = LocalJobVault::Instance().CountPendingOutbox();
    TelemetryState::Instance().Write([pending](TelemetrySnapshot& s) {
        s.pending_offline_jobs_count = pending;
    });
    if (pending <= 0) {
        return;
    }

    is_flushing_outbox_.store(true);
    EnqueueTask([this]() {
        ExecuteOutboxFlushWorker();
    });
}

void ApiClient::ExecuteOutboxFlushWorker() {
    struct ScopeGuard {
        std::atomic<bool>& flag;
        ~ScopeGuard() { flag.store(false); }
    } guard{is_flushing_outbox_};

    try {
        const auto cfg = ConfigManager::Instance().GetConfig();
        if (cfg.driver_token.empty() || cfg.api_base_url.empty()) {
            return;
        }

        // Cross-process lock so Plugin and Nismara Companion never upload the same file simultaneously
        ScopedOutboxSyncLock sync_lock;
        if (!sync_lock.IsLocked()) {
            return;
        }

        const auto entries = LocalJobVault::Instance().LoadPendingOutbox(cfg.driver_token);
        if (entries.empty()) {
            TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
                s.pending_offline_jobs_count = 0;
            });
            return;
        }

        Logger::Instance().Info("OUTBOX", "Flushing " + std::to_string(entries.size()) + " pending offline job(s)...");

        const std::string endpoint = "/api/tracker/jobs/sync-offline";
        const std::string full_url = cfg.api_base_url + endpoint;
        const std::wstring wide_url = Utf8ToWide(full_url);

        URL_COMPONENTS url_comp = {};
        url_comp.dwStructSize = sizeof(url_comp);
        wchar_t host_name[256] = {0};
        wchar_t url_path[512] = {0};
        url_comp.lpszHostName = host_name;
        url_comp.dwHostNameLength = static_cast<DWORD>(std::size(host_name));
        url_comp.lpszUrlPath = url_path;
        url_comp.dwUrlPathLength = static_cast<DWORD>(std::size(url_path));

        if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0, &url_comp)) {
            return;
        }

        bool any_synced = false;
        for (const auto& entry : entries) {
            if (shutting_down_.load()) break;

            HINTERNET h_session = WinHttpOpen(
                L"NismaraTracker/1.0 (Windows x64; Outbox Sync)",
                WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0);
            if (!h_session) break;

            WinHttpSetTimeouts(h_session, 5000, 5000, 15000, 15000);

            HINTERNET h_connect = WinHttpConnect(h_session, host_name, url_comp.nPort, 0);
            if (!h_connect) {
                const DWORD err = GetLastError();
                WinHttpCloseHandle(h_session);
                Logger::Instance().Warn("OUTBOX", "WinHttpConnect failed for " + entry.client_job_uuid + " (err=" + std::to_string(err) + "); kept in local outbox");
                TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
                    s.is_offline_mode = true;
                    s.active_job_sync_status = "Tersimpan Lokal (Offline)";
                });
                break;
            }

            const DWORD request_flags = (url_comp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
            HINTERNET h_request = WinHttpOpenRequest(
                h_connect,
                L"POST",
                url_path,
                nullptr,
                WINHTTP_NO_REFERER,
                WINHTTP_DEFAULT_ACCEPT_TYPES,
                request_flags);
            if (!h_request) {
                WinHttpCloseHandle(h_connect);
                WinHttpCloseHandle(h_session);
                break;
            }

            // Direct Client-to-R2 optimization: strip `routePath` out of the HTTP body sent to
            // `nismara-tracker-server` (`journalProof` HMAC does not hash `routePath`) and hand
            // the points off to Nismara Companion (`data/pending_routes/<jobId>.nsmroute`) for
            // gzip compression & direct PUT to Cloudflare R2 after Stage-1 completion succeeds.
            std::string body_to_send = entry.json_payload;
            nlohmann::json extracted_route_points = nlohmann::json::array();
            std::string extracted_game_id = "1";
            std::string extracted_draft_route_url;
            {
                auto body_json = nlohmann::json::parse(entry.json_payload, nullptr, false);
                if (!body_json.is_discarded() && body_json.is_object()) {
                    extracted_game_id = SafeJsonString(body_json, "gameId", "1");
                    extracted_draft_route_url = SafeJsonString(body_json, "draftRouteUrl", "");
                    const std::string end_ev = SafeJsonString(body_json, "endEvent", "complete");
                    if (end_ev == "complete" &&
                        body_json.contains("routePath") &&
                        body_json["routePath"].is_array() &&
                        (!body_json["routePath"].empty() || !extracted_draft_route_url.empty())) {
                        extracted_route_points = std::move(body_json["routePath"]);
                        body_json.erase("routePath");
                        body_json["routeUploadMode"] = "direct_r2";
                        body_json["routePointsCount"] = static_cast<int32_t>(extracted_route_points.size());
                        body_to_send = body_json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
                    }
                }
            }

            const std::wstring headers = security::BuildSignedHeadersW(
                "POST",
                endpoint,
                body_to_send,
                cfg.driver_token,
                NISMARA_VERSION,
                {},
                ResolveActiveGameLabel());

            BOOL send_ok = WinHttpSendRequest(
                h_request,
                headers.c_str(),
                static_cast<DWORD>(headers.size()),
                const_cast<char*>(body_to_send.data()),
                static_cast<DWORD>(body_to_send.size()),
                static_cast<DWORD>(body_to_send.size()),
                0);

            if (!send_ok || !WinHttpReceiveResponse(h_request, nullptr)) {
                const DWORD err = GetLastError();
                WinHttpCloseHandle(h_request);
                WinHttpCloseHandle(h_connect);
                WinHttpCloseHandle(h_session);
                Logger::Instance().Warn("OUTBOX", "Network send/receive failed for " + entry.client_job_uuid + " (err=" + std::to_string(err) + "); kept in local outbox");
                TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
                    s.is_offline_mode = true;
                    s.active_job_sync_status = "Tersimpan Lokal (Menunggu Koneksi)";
                });
                break;
            }

            DWORD status_code = 0;
            DWORD status_size = sizeof(status_code);
            WinHttpQueryHeaders(
                h_request,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &status_code,
                &status_size,
                WINHTTP_NO_HEADER_INDEX);

            std::string response_body;
            DWORD bytes_avail = 0;
            while (WinHttpQueryDataAvailable(h_request, &bytes_avail) && bytes_avail > 0) {
                std::vector<char> chunk(bytes_avail);
                DWORD bytes_read = 0;
                if (WinHttpReadData(h_request, chunk.data(), bytes_avail, &bytes_read) && bytes_read > 0) {
                    response_body.append(chunk.data(), bytes_read);
                } else {
                    break;
                }
            }

            WinHttpCloseHandle(h_request);
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);

            const auto parsed = nlohmann::json::parse(response_body, nullptr, false);
            const bool ok = (status_code == 200) && !parsed.is_discarded() &&
                            parsed.is_object() && SafeJsonBool(parsed, "success", false);

            if (ok) {
                LocalJobVault::Instance().RemovePendingOutbox(entry.file_path);
                any_synced = true;

                const auto data = (parsed.contains("data") && parsed["data"].is_object())
                                      ? parsed["data"]
                                      : nlohmann::json::object();
                const bool is_canceled = SafeJsonBool(data, "canceled", false);
                const std::string job_id = SafeJsonString(data, "jobId", "");

                if (is_canceled) {
                    const int32_t pen = SafeJsonInt32(data, "penaltyPointsAdded", 5);
                    Logger::Instance().Info(
                        "OUTBOX",
                        "Synced canceled job #" + job_id + " (uuid=" + entry.client_job_uuid +
                            ", penalty=+" + std::to_string(pen) + " pts)");
                    TelemetryState::Instance().Write([&](TelemetrySnapshot& s) {
                        s.is_offline_mode = false;
                        s.active_job_sync_status = "Job #" + job_id + " Canceled (+" + std::to_string(pen) + " Penalty Pts)";
                    });
                } else {
                    if (!job_id.empty() && (!extracted_route_points.empty() || !extracted_draft_route_url.empty())) {
                        try {
                            const auto comp_data = ConfigManager::Instance().GetCompanionDataDirectory();
                            if (!comp_data.empty()) {
                                const auto routes_dir = comp_data / L"pending_routes";
                                std::error_code ec;
                                std::filesystem::create_directories(routes_dir, ec);
                                nlohmann::json route_doc = {
                                    {"jobId", job_id},
                                    {"gameId", extracted_game_id},
                                    {"points", extracted_route_points},
                                };
                                if (!extracted_draft_route_url.empty()) {
                                    route_doc["draftRouteUrl"] = extracted_draft_route_url;
                                }
                                const std::string route_text =
                                    route_doc.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
                                const auto target = routes_dir / (job_id + ".nsmroute");
                                const auto tmp = routes_dir / (job_id + ".nsmroute.tmp");
                                {
                                    std::ofstream rf(tmp, std::ios::out | std::ios::trunc | std::ios::binary);
                                    if (rf.is_open()) {
                                        rf.write(route_text.data(), static_cast<std::streamsize>(route_text.size()));
                                    }
                                }
                                MoveFileExW(tmp.wstring().c_str(), target.wstring().c_str(), MOVEFILE_REPLACE_EXISTING);
                            }
                        } catch (...) {}
                    }
                    const std::string game_mode = SafeJsonString(data, "gameMode", "sp");
                    const int32_t dist_km = SafeJsonInt32(data, "distanceKm", 0);
                    const int32_t rev_nc = SafeJsonInt32(data, "revenue", 0);

                    int32_t base_nc = 0, mp_bonus_nc = 0, hardcore_nc = 0, nplus_nc = 0;
                    if (data.contains("nc") && data["nc"].is_object()) {
                        const auto& nc_obj = data["nc"];
                        base_nc = SafeJsonInt32(nc_obj, "base", 0) + SafeJsonInt32(nc_obj, "special", 0);
                        mp_bonus_nc = SafeJsonInt32(nc_obj, "truckersmp", 0) + SafeJsonInt32(nc_obj, "haulmp", 0);
                        hardcore_nc = SafeJsonInt32(nc_obj, "hardcore", 0);
                        nplus_nc = SafeJsonInt32(nc_obj, "nismaraplus", 0) + SafeJsonInt32(nc_obj, "booster", 0) +
                                   SafeJsonInt32(nc_obj, "event", 0) + SafeJsonInt32(nc_obj, "userBoost", 0);
                    }
                    int32_t cost_nc = (data.contains("ncCost") && data["ncCost"].is_object())
                                          ? SafeJsonInt32(data["ncCost"], "total", 0) : 0;
                    int32_t tax_nc = (data.contains("tax") && data["tax"].is_object())
                                         ? SafeJsonInt32(data["tax"], "amount", 0) : 0;
                    int32_t total_xp = (data.contains("xp") && data["xp"].is_object())
                                           ? SafeJsonInt32(data["xp"], "total", 0) : 0;
                    int32_t pen_pts = (data.contains("penalty") && data["penalty"].is_object())
                                          ? SafeJsonInt32(data["penalty"], "total", 0) : 0;

                    const bool is_hc = SafeJsonBool(data, "hardcoreEligible", SafeJsonBool(data, "isHardcore", false));
                    const double hc_pts = SafeJsonDouble(data, "hardcorePoints", 0.0);
                    int32_t stars_dist = 0, stars_mass = 0, stars_dmg = 0, stars_fines = 0;
                    float stars_fuel = 0.0f, stars_total = 0.0f;
                    if (data.contains("deliveryRating") && data["deliveryRating"].is_object()) {
                        const auto& r = data["deliveryRating"];
                        stars_dist = SafeJsonInt32(r, "distanceStars", 0);
                        stars_mass = SafeJsonInt32(r, "massStars", 0);
                        stars_dmg = SafeJsonInt32(r, "damageStars", 0);
                        stars_fuel = static_cast<float>(SafeJsonDouble(r, "fuelStars", 0.0));
                        stars_fines = SafeJsonInt32(r, "finesStars", 0);
                        stars_total = static_cast<float>(SafeJsonDouble(r, "totalStars", 0.0));
                    }
                    const std::string hc_reason = SafeJsonString(data, "hardcoreDisqualifyReason", "");
                    const std::string rec_cat = SafeJsonString(data, "jobCategory", "truck");
                    const float rec_sat = static_cast<float>(SafeJsonDouble(data, "passengerSatisfaction", 0.0));
                    const int32_t rec_pax = SafeJsonInt32(data, "totalPassengers", 0);
                    float rec_punctuality = 100.0f;
                    if (data.contains("punctuality") && data["punctuality"].is_object()) {
                        rec_punctuality = static_cast<float>(SafeJsonDouble(data["punctuality"], "punctualityRate", 100.0));
                    }
                    float rec_comfort = 100.0f;
                    if (data.contains("comfort") && data["comfort"].is_object()) {
                        rec_comfort = static_cast<float>(SafeJsonDouble(data["comfort"], "comfortScore", 100.0));
                    }

                    Logger::Instance().Info(
                        "OUTBOX",
                        "Synced completed job #" + job_id + " (uuid=" + entry.client_job_uuid +
                            ", cat=" + rec_cat + ", dist=" + std::to_string(dist_km) + " km, rev=+" +
                            std::to_string(rev_nc) + " NC, hc=" + (is_hc ? "YES" : "NO") +
                            (hc_reason.empty() ? "" : ", reason=" + hc_reason) + ")");

                    TelemetryState::Instance().Write([&](TelemetrySnapshot& s) {
                        s.is_offline_mode = false;
                        s.active_job_sync_status = "Completed Job #" + job_id + " (+" + std::to_string(rev_nc) + " NC)";
                        s.has_last_job_receipt = true;
                        s.last_receipt_job_id = job_id;
                        s.last_receipt_game_mode = game_mode;
                        s.last_receipt_distance_km = dist_km;
                        s.last_receipt_revenue_nc = rev_nc;
                        s.last_receipt_base_nc = base_nc;
                        s.last_receipt_mp_bonus_nc = mp_bonus_nc;
                        s.last_receipt_hardcore_nc = hardcore_nc;
                        s.last_receipt_nplus_nc = nplus_nc;
                        s.last_receipt_cost_nc = cost_nc;
                        s.last_receipt_tax_nc = tax_nc;
                        s.last_receipt_xp = total_xp;
                        s.last_receipt_penalty_pts = pen_pts;
                        s.last_receipt_is_hardcore = is_hc;
                        s.last_receipt_hardcore_points = hc_pts;
                        s.last_receipt_stars_distance = stars_dist;
                        s.last_receipt_stars_mass = stars_mass;
                        s.last_receipt_stars_damage = stars_dmg;
                        s.last_receipt_stars_fuel = stars_fuel;
                        s.last_receipt_stars_fines = stars_fines;
                        s.last_receipt_stars_total = stars_total;
                        s.last_receipt_disqualify_reason = hc_reason;
                        s.last_receipt_job_category = rec_cat;
                        s.last_receipt_passenger_satisfaction = rec_sat;
                        s.last_receipt_punctuality_rate = rec_punctuality;
                        s.last_receipt_comfort_score = rec_comfort;
                        s.last_receipt_total_passengers = rec_pax;
                    });
                }
            } else if (status_code == 403 || status_code == 400) {
                const std::string err_code = (!parsed.is_discarded() && parsed.is_object())
                                                 ? SafeJsonString(parsed, "errorCode", "")
                                                 : "";
                const std::string err_msg = (!parsed.is_discarded() && parsed.is_object())
                                                ? SafeJsonString(parsed, "error", "Server rejected outbox")
                                                : "Invalid JSON response";
                if (err_code == "INVALID_JOB_PROOF" || status_code == 400) {
                    LocalJobVault::Instance().QuarantinePendingOutbox(entry.file_path);
                    Logger::Instance().Warn(
                        "OUTBOX",
                        "Quarantined rejected outbox job " + entry.client_job_uuid +
                            " (HTTP " + std::to_string(status_code) + ", code=" + err_code + ", msg=" + err_msg + ")");
                } else {
                    Logger::Instance().Warn(
                        "OUTBOX",
                        "Deferred outbox job " + entry.client_job_uuid +
                            " (HTTP " + std::to_string(status_code) + ", code=" + err_code + ", msg=" + err_msg + ")");
                    break;
                }
            } else {
                Logger::Instance().Warn(
                    "OUTBOX",
                    "Server error syncing " + entry.client_job_uuid +
                        " (HTTP " + std::to_string(status_code) + "); will retry later");
                TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
                    s.is_offline_mode = true;
                });
                break;
            }
        }

        const int32_t remaining = LocalJobVault::Instance().CountPendingOutbox();
        TelemetryState::Instance().Write([remaining](TelemetrySnapshot& s) {
            s.pending_offline_jobs_count = remaining;
            if (remaining == 0) {
                s.is_offline_mode = false;
            }
        });

        if (any_synced) {
            SyncAccountAsync();
        }
    } catch (...) {}
}

void ApiClient::PayPenaltyPointsAsync(int32_t points_to_pay) {
    if (shutting_down_.load() || points_to_pay <= 0) {
        return;
    }
    const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty()) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.penalty_action_message = "Token driver belum dikonfigurasi.";
            acc.penalty_action_is_error = true;
            acc.penalty_action_time_remaining = 5.0f;
        });
        return;
    }

    TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
        acc.penalty_action_message = "Memproses pembayaran poin penalti...";
        acc.penalty_action_is_error = false;
        acc.penalty_action_time_remaining = 3.0f;
    });

    nlohmann::json body = {
        {"pointsToPay", points_to_pay}
    };

    std::string payload = body.dump();
    EnqueueTask([this, payload = std::move(payload)]() mutable {
        ExecutePointsWorker("/api/tracker/points/pay", std::move(payload), "pay");
    });
}

void ApiClient::UsePenaltyTicketAsync(int32_t tickets_to_use) {
    if (shutting_down_.load() || tickets_to_use <= 0) {
        return;
    }
    const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty()) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.penalty_action_message = "Token driver belum dikonfigurasi.";
            acc.penalty_action_is_error = true;
            acc.penalty_action_time_remaining = 5.0f;
        });
        return;
    }

    TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
        acc.penalty_action_message = "Menggunakan tiket hapus penalti...";
        acc.penalty_action_is_error = false;
        acc.penalty_action_time_remaining = 3.0f;
    });

    nlohmann::json body = {
        {"amountToUse", tickets_to_use}
    };

    std::string payload = body.dump();
    EnqueueTask([this, payload = std::move(payload)]() mutable {
        ExecutePointsWorker("/api/tracker/points/use-ticket", std::move(payload), "use_ticket");
    });
}

void ApiClient::ExecutePointsWorker(
    std::string endpoint,
    std::string json_body,
    std::string action_type) {
    (void)action_type;
    try {
        const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty() || cfg.api_base_url.empty()) {
        return;
    }

    const std::string full_url = cfg.api_base_url + endpoint;
    const std::wstring wide_url = Utf8ToWide(full_url);

    URL_COMPONENTS url_comp = {};
    url_comp.dwStructSize = sizeof(url_comp);
    wchar_t host_name[256] = {0};
    wchar_t url_path[512] = {0};
    url_comp.lpszHostName = host_name;
    url_comp.dwHostNameLength = static_cast<DWORD>(std::size(host_name));
    url_comp.lpszUrlPath = url_path;
    url_comp.dwUrlPathLength = static_cast<DWORD>(std::size(url_path));

    if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0, &url_comp)) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.penalty_action_message = "URL API tidak valid.";
            acc.penalty_action_is_error = true;
            acc.penalty_action_time_remaining = 5.0f;
        });
        return;
    }

    HINTERNET h_session = WinHttpOpen(
        L"NismaraTracker/1.0 (Windows x64)",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!h_session) return;

    WinHttpSetTimeouts(h_session, 5000, 5000, 10000, 10000);

    HINTERNET h_connect = WinHttpConnect(
        h_session,
        host_name,
        url_comp.nPort,
        0);
    if (!h_connect) {
        WinHttpCloseHandle(h_session);
        return;
    }

    DWORD flags = (url_comp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET h_request = WinHttpOpenRequest(
        h_connect,
        L"POST",
        url_path,
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        flags);

    if (!h_request) {
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
        return;
    }

    const std::wstring headers = security::BuildSignedHeadersW(
        "POST",
        endpoint,
        json_body,
        cfg.driver_token,
        NISMARA_VERSION,
        {},
        ResolveActiveGameLabel());

    BOOL sent = WinHttpSendRequest(
        h_request,
        headers.c_str(),
        static_cast<DWORD>(headers.size()),
        const_cast<char*>(json_body.c_str()),
        static_cast<DWORD>(json_body.size()),
        static_cast<DWORD>(json_body.size()),
        0);

    if (!sent || !WinHttpReceiveResponse(h_request, nullptr)) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.penalty_action_message = "Koneksi ke tracker server gagal.";
            acc.penalty_action_is_error = true;
            acc.penalty_action_time_remaining = 5.0f;
        });
        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
        return;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(
        h_request,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &status_code,
        &status_size,
        WINHTTP_NO_HEADER_INDEX);

    std::string response_body;
    DWORD bytes_available = 0;
    while (WinHttpQueryDataAvailable(h_request, &bytes_available) && bytes_available > 0) {
        std::vector<char> buf(bytes_available + 1, 0);
        DWORD bytes_read = 0;
        if (WinHttpReadData(h_request, buf.data(), bytes_available, &bytes_read) && bytes_read > 0) {
            response_body.append(buf.data(), bytes_read);
        }
    }

    WinHttpCloseHandle(h_request);
    WinHttpCloseHandle(h_connect);
    WinHttpCloseHandle(h_session);

    try {
        nlohmann::json res_json = nlohmann::json::parse(response_body);
        const bool success = res_json.value("success", false);
        const std::string msg = success
                                    ? res_json.value("message", "Operasi berhasil!")
                                    : res_json.value("error", "Gagal memproses aksi penalti.");

        TelemetryState::Instance().WriteDriverAccount([&msg, success](DriverAccountProfile& acc) {
            acc.penalty_action_message = msg;
            acc.penalty_action_is_error = !success;
            acc.penalty_action_time_remaining = 6.0f;
        });

        if (success) {
            // Segera sinkronisasi ulang data profil, saldo NC, tiket safebox, dan poin penalti
            SyncAccountAsync();
        }
    } catch (...) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.penalty_action_message = "Respon server tidak valid.";
            acc.penalty_action_is_error = true;
            acc.penalty_action_time_remaining = 5.0f;
        });
    }
    } catch (...) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.penalty_action_message = "Gagal memproses permintaan (exception).";
            acc.penalty_action_is_error = true;
            acc.penalty_action_time_remaining = 5.0f;
        });
    }
}

void ApiClient::ExecuteJobPostWorker(
    std::string endpoint,
    std::string json_body,
    std::string event_kind) {
    try {
        const auto cfg = ConfigManager::Instance().GetConfig();
    if (cfg.driver_token.empty() || cfg.api_base_url.empty()) {
        return;
    }

    const std::string full_url = cfg.api_base_url + endpoint;
    const std::wstring wide_url = Utf8ToWide(full_url);

    URL_COMPONENTS url_comp = {};
    url_comp.dwStructSize = sizeof(url_comp);

    wchar_t host_name[256] = {0};
    wchar_t url_path[512] = {0};
    url_comp.lpszHostName = host_name;
    url_comp.dwHostNameLength = static_cast<DWORD>(std::size(host_name));
    url_comp.lpszUrlPath = url_path;
    url_comp.dwUrlPathLength = static_cast<DWORD>(std::size(url_path));

    if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0, &url_comp)) {
        Logger::Instance().Error("API", "Invalid API URL for POST " + endpoint);
        TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
            s.active_job_sync_status = "Invalid API URL";
        });
        return;
    }

    HINTERNET h_session = WinHttpOpen(
        L"NismaraTracker/1.0 (Windows x64; SCS Job Processor)",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);

    if (!h_session) {
        Logger::Instance().Error("API", "WinHttpOpen failed for POST " + endpoint + " (err=" + std::to_string(GetLastError()) + ")");
        return;
    }

    WinHttpSetTimeouts(h_session, 5000, 5000, 10000, 10000);

    HINTERNET h_connect = WinHttpConnect(h_session, host_name, url_comp.nPort, 0);
    if (!h_connect) {
        const DWORD err = GetLastError();
        WinHttpCloseHandle(h_session);
        Logger::Instance().Warn("API", "WinHttpConnect failed for POST " + endpoint + " (err=" + std::to_string(err) + ")");
        TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
            s.is_offline_mode = true;
            s.active_job_sync_status = "Tersimpan Lokal (Offline)";
        });
        return;
    }

    const DWORD request_flags = (url_comp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET h_request = WinHttpOpenRequest(
        h_connect,
        L"POST",
        url_path,
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        request_flags);

    if (!h_request) {
        const DWORD err = GetLastError();
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
        Logger::Instance().Error("API", "WinHttpOpenRequest failed for POST " + endpoint + " (err=" + std::to_string(err) + ")");
        return;
    }

    const std::wstring headers = security::BuildSignedHeadersW(
        "POST",
        endpoint,
        json_body,
        cfg.driver_token,
        NISMARA_VERSION,
        {},
        ResolveActiveGameLabel());

    BOOL send_ok = WinHttpSendRequest(
        h_request,
        headers.c_str(),
        static_cast<DWORD>(headers.size()),
        const_cast<char*>(json_body.data()),
        static_cast<DWORD>(json_body.size()),
        static_cast<DWORD>(json_body.size()),
        0);

    if (!send_ok || !WinHttpReceiveResponse(h_request, nullptr)) {
        const DWORD err = GetLastError();
        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
        Logger::Instance().Warn("API", "POST " + endpoint + " network error (err=" + std::to_string(err) + "); falling back to local mode");
        TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
            s.is_offline_mode = true;
            s.active_job_sync_status = "Tersimpan Lokal (Offline)";
        });
        return;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(
        h_request,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &status_code,
        &status_size,
        WINHTTP_NO_HEADER_INDEX);

    std::string response_body;
    DWORD bytes_avail = 0;
    while (WinHttpQueryDataAvailable(h_request, &bytes_avail) && bytes_avail > 0) {
        std::vector<char> chunk(bytes_avail);
        DWORD bytes_read = 0;
        if (WinHttpReadData(h_request, chunk.data(), bytes_avail, &bytes_read) && bytes_read > 0) {
            response_body.append(chunk.data(), bytes_read);
        } else {
            break;
        }
    }

    WinHttpCloseHandle(h_request);
    WinHttpCloseHandle(h_connect);
    WinHttpCloseHandle(h_session);

    const auto parsed = nlohmann::json::parse(response_body, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object() || !parsed.value("success", false)) {
        const std::string err_msg = (!parsed.is_discarded() && parsed.is_object())
                                        ? SafeJsonString(parsed, "error", "Server rejected job event")
                                        : "Invalid server response";
        Logger::Instance().Warn(
            "API",
            "POST " + endpoint + " rejected (HTTP " + std::to_string(status_code) + "): " + err_msg);
        TelemetryState::Instance().Write([&err_msg](TelemetrySnapshot& s) {
            s.active_job_sync_status = "Error: " + err_msg;
        });
        return;
    }

    const auto data = parsed.contains("data") && parsed["data"].is_object() ? parsed["data"] : nlohmann::json::object();

    if (event_kind == "start") {
        const std::string job_id = SafeJsonString(data, "jobId", "");
        const double locked_price = SafeJsonDouble(data, "lockedCargoPrice", 1.5);
        const bool is_special = SafeJsonBool(data, "isSpecialContract", false);
        const bool resumed = SafeJsonBool(data, "resumed", false);
        const bool hc_start_ok = SafeJsonBool(data, "isHardcoreEligibleAtStart", true);
        const std::string hc_reason = SafeJsonString(data, "hardcoreDisqualifyReason", "");
        const std::string draft_route_url = SafeJsonString(data, "draftRouteUrl", "");

        Logger::Instance().Info(
            "API",
            std::string("Job ") + (resumed ? "resumed" : "started") + " #" + job_id +
                " (hcStart=" + (hc_start_ok ? "OK" : "NO") +
                (hc_reason.empty() ? "" : ", reason=" + hc_reason) +
                (draft_route_url.empty() ? "" : ", draftRoute=yes") + ")");

        LocalJobVault::Instance().UpdateServerJobId(job_id, cfg.driver_token);
        if (resumed && !draft_route_url.empty()) {
            LocalJobVault::Instance().MarkCloudResumedDraftUrl(job_id, draft_route_url, cfg.driver_token);
        }

        TelemetryState::Instance().Write([&](TelemetrySnapshot& s) {
            s.is_offline_mode = false;
            s.active_job_db_id = job_id;
            s.active_job_locked_price = locked_price;
            s.active_job_is_special = is_special;
            if (data.contains("companyReputation") && data["companyReputation"].is_object()) {
                const auto& cr = data["companyReputation"];
                s.company_rep_available = true;
                s.company_rep_score = SafeJsonDouble(cr, "effectiveScore", 0.0);
                s.company_rep_tier = SafeJsonInt32(cr, "tier", 1);
                s.company_rep_tier_label = SafeJsonString(cr, "tierLabel", "Mitra Baru");
                s.company_rep_bonus_pct = SafeJsonDouble(cr, "potentialBonusPct", 0.0);
                if (cr.contains("source") && cr["source"].is_object()) {
                    s.company_rep_source_name = SafeJsonString(cr["source"], "name", "");
                    s.company_rep_source_score = SafeJsonDouble(cr["source"], "score", 0.0);
                } else {
                    s.company_rep_source_name.clear();
                    s.company_rep_source_score = 0.0;
                }
                if (cr.contains("destination") && cr["destination"].is_object()) {
                    s.company_rep_dest_name = SafeJsonString(cr["destination"], "name", "");
                    s.company_rep_dest_score = SafeJsonDouble(cr["destination"], "score", 0.0);
                } else {
                    s.company_rep_dest_name.clear();
                    s.company_rep_dest_score = 0.0;
                }
            }
            s.active_job_sync_status = (resumed ? "Resumed Job #" : "Recording Job #") + job_id;
            if (resumed) {
                s.active_job_resumed_from_cloud = true;
                if (!draft_route_url.empty()) {
                    s.active_job_draft_route_url = draft_route_url;
                }
            }
            s.hardcore_eligible_at_start = hc_start_ok;
            if (!hc_start_ok) {
                s.hardcore_disqualified = true;
                if (!hc_reason.empty()) {
                    s.hardcore_disqualify_reason = hc_reason;
                }
            }

            if (resumed && data.contains("checkpoint") && data["checkpoint"].is_object()) {
                const auto& cp = data["checkpoint"];
                const float cp_dist = static_cast<float>(SafeJsonDouble(cp, "drivenDistanceKm", 0.0));
                if (cp_dist > s.job_driven_distance_km) {
                    s.job_resumed_driven_distance_km = cp_dist;
                    s.job_driven_distance_km = cp_dist;
                    s.job_session_start_odometer_km = s.odometer_km;
                }
                s.job_fuel_consumed_liters = std::max(s.job_fuel_consumed_liters, static_cast<float>(SafeJsonDouble(cp, "fuelUsedLiters", 0.0)));
                s.job_max_speed_kmh = std::max(s.job_max_speed_kmh, static_cast<float>(SafeJsonDouble(cp, "maxSpeedKmh", 0.0)));
                s.job_accum_vehicle_damage = std::max(s.job_accum_vehicle_damage, static_cast<float>(SafeJsonDouble(cp, "accumVehicleDamage", 0.0)));
                s.job_accum_trailer_damage = std::max(s.job_accum_trailer_damage, static_cast<float>(SafeJsonDouble(cp, "accumTrailerDamage", 0.0)));
                s.job_accum_cargo_damage = std::max(s.job_accum_cargo_damage, static_cast<float>(SafeJsonDouble(cp, "accumCargoDamage", 0.0)));

                const std::string cp_cat = SafeJsonString(cp, "jobCategory", SafeJsonString(data, "jobCategory", ""));
                if (!cp_cat.empty()) {
                    s.job_category = cp_cat;
                }
                if (cp.contains("stops") && cp["stops"].is_array() && !cp["stops"].empty()) {
                    s.coach_stops = DeserializeCoachStops(cp["stops"]);
                } else if (data.contains("stops") && data["stops"].is_array() && !data["stops"].empty()) {
                    s.coach_stops = DeserializeCoachStops(data["stops"]);
                }
                if (cp.contains("currentStage")) {
                    s.coach_current_stage = std::max(s.coach_current_stage, static_cast<uint32_t>(std::max(0, SafeJsonInt32(cp, "currentStage", 0))));
                }
                if (cp.contains("passengerSatisfaction")) {
                    const float sat_pct = static_cast<float>(SafeJsonDouble(cp, "passengerSatisfaction", 100.0));
                    s.coach_satisfaction = std::clamp(sat_pct / 100.0f, 0.0f, 1.0f);
                }
                if (cp.contains("minPassengerSatisfaction")) {
                    const float min_sat_pct = static_cast<float>(SafeJsonDouble(cp, "minPassengerSatisfaction", 100.0));
                    s.coach_min_satisfaction = std::min(s.coach_min_satisfaction, std::clamp(min_sat_pct / 100.0f, 0.0f, 1.0f));
                }
                if (cp.contains("averageSpeedKmh")) {
                    s.job_average_speed_kmh = static_cast<float>(SafeJsonDouble(cp, "averageSpeedKmh", 0.0));
                }
                if (cp.contains("speedCompliance") && cp["speedCompliance"].is_object()) {
                    const auto& sc = cp["speedCompliance"];
                    s.sustained_race_miles = s.sustained_race_miles || SafeJsonBool(sc, "sustainedRaceMiles", false);
                    s.sustained_invalid_stats = s.sustained_invalid_stats || SafeJsonBool(sc, "sustainedInvalidStats", false);
                    s.max_continuous_overspeed_sec = std::max(s.max_continuous_overspeed_sec, static_cast<float>(SafeJsonDouble(sc, "maxRaceStreakSec", SafeJsonDouble(sc, "maxContinuousOverspeedSec", 0.0))));
                    s.max_continuous_invalid_sec = std::max(s.max_continuous_invalid_sec, static_cast<float>(SafeJsonDouble(sc, "maxInvalidStreakSec", SafeJsonDouble(sc, "maxContinuousInvalidSec", 0.0))));
                }
                if (cp.contains("comfort") && cp["comfort"].is_object()) {
                    const auto& cf = cp["comfort"];
                    s.comfort_score = std::min(s.comfort_score, static_cast<float>(SafeJsonDouble(cf, "comfortScore", 100.0)));
                    s.max_lateral_g = std::max(s.max_lateral_g, static_cast<float>(SafeJsonDouble(cf, "maxLateralG", 0.0)));
                    s.max_braking_g = std::max(s.max_braking_g, static_cast<float>(SafeJsonDouble(cf, "maxBrakingG", 0.0)));
                    s.harsh_braking_count = std::max(s.harsh_braking_count, SafeJsonInt32(cf, "harshBrakingCount", 0));
                    s.sharp_turn_count = std::max(s.sharp_turn_count, SafeJsonInt32(cf, "sharpTurnCount", 0));
                    s.hard_accel_count = std::max(s.hard_accel_count, SafeJsonInt32(cf, "hardAccelCount", 0));
                }

                if (SafeJsonBool(cp, "hardcoreDisqualified", false)) {
                    s.hardcore_disqualified = true;
                    s.hardcore_disqualify_reason = SafeJsonString(cp, "hardcoreDisqualifyReason", "Disqualified in previous session");
                }
                if (cp.contains("fines") && cp["fines"].is_array() && s.job_fines.empty()) {
                    for (const auto& item : cp["fines"]) {
                        if (item.is_object()) {
                            std::string off = SafeJsonString(item, "offence", "unknown");
                            int64_t amt = SafeJsonInt64(item, "amount", 0);
                            if (amt > 0) s.job_fines.emplace_back(off, amt);
                        }
                    }
                }
                if (cp.contains("incidents") && cp["incidents"].is_array() && s.job_incidents.empty()) {
                    s.job_incidents = DeserializeIncidentsJson(cp["incidents"]);
                }
            }
        });
    } else if (event_kind == "complete") {
        const std::string job_id = data.value("jobId", "");
        const std::string game_mode = data.value("gameMode", "sp");
        const int32_t dist_km = data.value("distanceKm", 0);
        const int32_t rev_nc = data.value("revenue", 0);

        int32_t base_nc = 0;
        int32_t mp_bonus_nc = 0;
        int32_t hardcore_nc = 0;
        int32_t nplus_nc = 0;
        if (data.contains("nc") && data["nc"].is_object()) {
            const auto& nc_obj = data["nc"];
            base_nc = nc_obj.value("base", 0) + nc_obj.value("special", 0);
            mp_bonus_nc = nc_obj.value("truckersmp", 0) + nc_obj.value("haulmp", 0);
            hardcore_nc = nc_obj.value("hardcore", 0);
            nplus_nc = nc_obj.value("nismaraplus", 0) + nc_obj.value("booster", 0) + nc_obj.value("event", 0) + nc_obj.value("userBoost", 0);
        }

        int32_t cost_nc = 0;
        if (data.contains("ncCost") && data["ncCost"].is_object()) {
            cost_nc = data["ncCost"].value("total", 0);
        }

        int32_t tax_nc = 0;
        if (data.contains("tax") && data["tax"].is_object()) {
            tax_nc = data["tax"].value("amount", 0);
        }

        int32_t total_xp = 0;
        if (data.contains("xp") && data["xp"].is_object()) {
            total_xp = data["xp"].value("total", 0);
        }

        int32_t pen_pts = 0;
        if (data.contains("penalty") && data["penalty"].is_object()) {
            pen_pts = data["penalty"].value("total", 0);
        }

        const bool is_hc = data.value("hardcoreEligible", false);
        const double hc_pts = data.value("hardcorePoints", 0.0);
        int32_t stars_dist = 0, stars_mass = 0, stars_dmg = 0, stars_fines = 0;
        float stars_fuel = 0.0f, stars_total = 0.0f;
        if (data.contains("deliveryRating") && data["deliveryRating"].is_object()) {
            const auto& r = data["deliveryRating"];
            stars_dist = SafeJsonInt32(r, "distanceStars", 0);
            stars_mass = SafeJsonInt32(r, "massStars", 0);
            stars_dmg = SafeJsonInt32(r, "damageStars", 0);
            stars_fuel = static_cast<float>(SafeJsonDouble(r, "fuelStars", 0.0));
            stars_fines = SafeJsonInt32(r, "finesStars", 0);
            stars_total = static_cast<float>(SafeJsonDouble(r, "totalStars", 0.0));
        }
        const std::string hc_reason = data.value("hardcoreDisqualifyReason", "");
        const std::string rec_cat = SafeJsonString(data, "jobCategory", "truck");
        const float rec_sat = static_cast<float>(SafeJsonDouble(data, "passengerSatisfaction", 0.0));
        const int32_t rec_pax = SafeJsonInt32(data, "totalPassengers", 0);
        float rec_punctuality = 100.0f;
        if (data.contains("punctuality") && data["punctuality"].is_object()) {
            rec_punctuality = static_cast<float>(SafeJsonDouble(data["punctuality"], "punctualityRate", 100.0));
        }
        float rec_comfort = 100.0f;
        if (data.contains("comfort") && data["comfort"].is_object()) {
            rec_comfort = static_cast<float>(SafeJsonDouble(data["comfort"], "comfortScore", 100.0));
        }

        Logger::Instance().Info(
            "API",
            "Job completed #" + job_id + " (cat=" + rec_cat + ", dist=" + std::to_string(dist_km) +
                " km, rev=+" + std::to_string(rev_nc) + " NC, hc=" + (is_hc ? "YES" : "NO") + ")");

        TelemetryState::Instance().Write([&](TelemetrySnapshot& s) {
            s.active_job_db_id.clear();
            s.active_job_sync_status = "Completed Job #" + job_id + " (+" + std::to_string(rev_nc) + " NC)";
            s.has_last_job_receipt = true;
            s.last_receipt_job_id = job_id;
            s.last_receipt_game_mode = game_mode;
            s.last_receipt_distance_km = dist_km;
            s.last_receipt_revenue_nc = rev_nc;
            s.last_receipt_base_nc = base_nc;
            s.last_receipt_mp_bonus_nc = mp_bonus_nc;
            s.last_receipt_hardcore_nc = hardcore_nc;
            s.last_receipt_nplus_nc = nplus_nc;
            s.last_receipt_cost_nc = cost_nc;
            s.last_receipt_tax_nc = tax_nc;
            s.last_receipt_xp = total_xp;
            s.last_receipt_penalty_pts = pen_pts;
            s.last_receipt_is_hardcore = is_hc;
            s.last_receipt_hardcore_points = hc_pts;
            s.last_receipt_stars_distance = stars_dist;
            s.last_receipt_stars_mass = stars_mass;
            s.last_receipt_stars_damage = stars_dmg;
            s.last_receipt_stars_fuel = stars_fuel;
            s.last_receipt_stars_fines = stars_fines;
            s.last_receipt_stars_total = stars_total;
            s.last_receipt_disqualify_reason = hc_reason;
            s.last_receipt_job_category = rec_cat;
            s.last_receipt_passenger_satisfaction = rec_sat;
            s.last_receipt_punctuality_rate = rec_punctuality;
            s.last_receipt_comfort_score = rec_comfort;
            s.last_receipt_total_passengers = rec_pax;
        });

        // Refresh driver wallet NC, XP, garage fuel, and fleet wear
        SyncAccountAsync();
    } else if (event_kind == "cancel") {
        const std::string job_id = data.value("jobId", "");
        const int32_t pen = data.value("penaltyPointsAdded", 5);
        Logger::Instance().Info(
            "API",
            "Job canceled #" + job_id + " (penalty=+" + std::to_string(pen) + " pts)");
        TelemetryState::Instance().Write([&](TelemetrySnapshot& s) {
            s.active_job_db_id.clear();
            s.active_job_sync_status = "Job #" + job_id + " Canceled (+" + std::to_string(pen) + " Penalty Pts)";
        });

        // Refresh driver penalty points
        SyncAccountAsync();
    }
    } catch (...) {}
}

void ApiClient::ExecuteJobCheckpointWorker(std::string endpoint, std::string json_body) {
    struct ScopeGuard {
        std::atomic<bool>& flag;
        ~ScopeGuard() { flag.store(false); }
    } guard{is_checkpointing_};

    try {
        const auto cfg = ConfigManager::Instance().GetConfig();
        if (cfg.driver_token.empty() || cfg.api_base_url.empty()) return;

        const std::string full_url = cfg.api_base_url + endpoint;
        const std::wstring wide_url = Utf8ToWide(full_url);

        URL_COMPONENTS url_comp{};
        url_comp.dwStructSize = sizeof(url_comp);
        wchar_t host_name[256] = {0};
        wchar_t url_path[1024] = {0};
        url_comp.lpszHostName = host_name;
        url_comp.dwHostNameLength = 256;
        url_comp.lpszUrlPath = url_path;
        url_comp.dwUrlPathLength = 1024;

        if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0, &url_comp)) {
            return;
        }

        HINTERNET h_session = WinHttpOpen(
            L"NismaraTracker/1.0 (Windows x64; Checkpoint)",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        if (!h_session) return;

        WinHttpSetTimeouts(h_session, 3000, 3000, 5000, 5000);

        HINTERNET h_connect = WinHttpConnect(h_session, host_name, url_comp.nPort, 0);
        if (!h_connect) {
            WinHttpCloseHandle(h_session);
            return;
        }

        const DWORD request_flags = (url_comp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET h_request = WinHttpOpenRequest(
            h_connect,
            L"POST",
            url_path,
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            request_flags);

        if (!h_request) {
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            return;
        }

        const std::wstring headers = security::BuildSignedHeadersW(
            "POST",
            endpoint,
            json_body,
            cfg.driver_token,
            NISMARA_VERSION,
            {},
            ResolveActiveGameLabel());

        BOOL send_ok = WinHttpSendRequest(
            h_request,
            headers.c_str(),
            static_cast<DWORD>(headers.size()),
            const_cast<char*>(json_body.data()),
            static_cast<DWORD>(json_body.size()),
            static_cast<DWORD>(json_body.size()),
            0);

        if (send_ok && WinHttpReceiveResponse(h_request, nullptr)) {
            DWORD status_code = 0;
            DWORD status_size = sizeof(status_code);
            WinHttpQueryHeaders(
                h_request,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &status_code,
                &status_size,
                WINHTTP_NO_HEADER_INDEX);

            if (status_code == 200) {
                TelemetryState::Instance().Write([](TelemetrySnapshot& s) {
                    s.checkpoint_status = "Tersimpan di Cloud";
                    s.checkpoint_status_timer = 5.0f;
                });
            }
        }

        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
    } catch (...) {}
}

void ApiClient::ExecuteLiveTelemetryWorker(std::string endpoint, std::string json_body) {
    struct ScopeGuard {
        std::atomic<bool>& flag;
        ~ScopeGuard() { flag.store(false); }
    } guard{is_posting_live_};

    try {
        const auto cfg = ConfigManager::Instance().GetConfig();
        if (cfg.driver_token.empty() || cfg.api_base_url.empty()) return;

        const std::string full_url = cfg.api_base_url + endpoint;
        const std::wstring wide_url = Utf8ToWide(full_url);

        URL_COMPONENTS url_comp{};
        url_comp.dwStructSize = sizeof(url_comp);
        wchar_t host_name[256] = {0};
        wchar_t url_path[1024] = {0};
        url_comp.lpszHostName = host_name;
        url_comp.dwHostNameLength = 256;
        url_comp.lpszUrlPath = url_path;
        url_comp.dwUrlPathLength = 1024;

        if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0, &url_comp)) {
            return;
        }

        HINTERNET h_session = WinHttpOpen(
            L"NismaraTracker/1.0 (Windows x64; Live GPS)",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        if (!h_session) return;

        // Very fast timeouts for live GPS ping
        WinHttpSetTimeouts(h_session, 2000, 2000, 3000, 3000);

        static auto last_live_err_log = std::chrono::steady_clock::time_point{};
        static bool live_was_failing = false;
        auto log_live_error_throttled = [&](const std::string& reason) {
            const auto now = std::chrono::steady_clock::now();
            const bool elapsed = (last_live_err_log.time_since_epoch().count() == 0) ||
                                 (std::chrono::duration<float>(now - last_live_err_log).count() >= 60.0f);
            live_was_failing = true;
            if (elapsed) {
                last_live_err_log = now;
                Logger::Instance().Warn("TELEMETRY", "Live heartbeat failed (" + endpoint + "): " + reason);
            }
        };

        HINTERNET h_connect = WinHttpConnect(h_session, host_name, url_comp.nPort, 0);
        if (!h_connect) {
            const DWORD err = GetLastError();
            WinHttpCloseHandle(h_session);
            log_live_error_throttled("WinHttpConnect err=" + std::to_string(err));
            return;
        }

        const DWORD request_flags = (url_comp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET h_request = WinHttpOpenRequest(
            h_connect,
            L"POST",
            url_path,
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            request_flags);

        if (!h_request) {
            const DWORD err = GetLastError();
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            log_live_error_throttled("WinHttpOpenRequest err=" + std::to_string(err));
            return;
        }

        const std::wstring headers = security::BuildSignedHeadersW(
            "POST",
            endpoint,
            json_body,
            cfg.driver_token,
            NISMARA_VERSION,
            {},
            ResolveActiveGameLabel());

        BOOL send_ok = WinHttpSendRequest(
            h_request,
            headers.c_str(),
            static_cast<DWORD>(headers.size()),
            const_cast<char*>(json_body.data()),
            static_cast<DWORD>(json_body.size()),
            static_cast<DWORD>(json_body.size()),
            0);

        if (!send_ok || !WinHttpReceiveResponse(h_request, nullptr)) {
            const DWORD err = GetLastError();
            log_live_error_throttled("send/receive err=" + std::to_string(err));
        } else {
            DWORD status_code = 0;
            DWORD status_size = sizeof(status_code);
            WinHttpQueryHeaders(
                h_request,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &status_code,
                &status_size,
                WINHTTP_NO_HEADER_INDEX);
            if (status_code >= 400) {
                log_live_error_throttled("HTTP " + std::to_string(status_code));
            } else if (live_was_failing) {
                live_was_failing = false;
                Logger::Instance().Info("TELEMETRY", "Live heartbeat recovered (HTTP " + std::to_string(status_code) + ")");
            }
        }

        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
    } catch (...) {}
}

void ApiClient::ExecuteSyncWorker(
    std::string base_url,
    std::string token,
    std::string steam_id,
    std::string game_id) {
    struct ScopeGuard {
        std::atomic<bool>& flag;
        ~ScopeGuard() { flag.store(false); }
    } guard{is_syncing_};

    try {
        const std::string full_url = base_url + "/api/tracker/me";
        LogDebugToFile("ExecuteSyncWorker connecting to Nismara Cloud (/api/tracker/me)");
        const std::wstring wide_url = Utf8ToWide(full_url);

    URL_COMPONENTS url_comp = {};
    url_comp.dwStructSize = sizeof(url_comp);

    wchar_t host_name[256] = {0};
    wchar_t url_path[512] = {0};
    url_comp.lpszHostName = host_name;
    url_comp.dwHostNameLength = static_cast<DWORD>(std::size(host_name));
    url_comp.lpszUrlPath = url_path;
    url_comp.dwUrlPathLength = static_cast<DWORD>(std::size(url_path));

    if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0, &url_comp)) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::NetworkError;
            acc.status_message = "Invalid Nismara Cloud API endpoint configuration.";
        });
        return;
    }

    HINTERNET h_session = WinHttpOpen(
        L"NismaraTracker/1.0 (Windows x64; SCS Telemetry Plugin)",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);

    if (!h_session) {
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::NetworkError;
            acc.status_message = "Failed to initialize WinHTTP session.";
        });
        return;
    }

    WinHttpSetTimeouts(h_session, 5000, 5000, 8000, 8000);

    HINTERNET h_connect = WinHttpConnect(h_session, host_name, url_comp.nPort, 0);
    if (!h_connect) {
        WinHttpCloseHandle(h_session);
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::NetworkError;
            acc.status_message = "Failed to connect to Nismara Cloud server.";
        });
        return;
    }

    const DWORD request_flags = (url_comp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET h_request = WinHttpOpenRequest(
        h_connect,
        L"POST",
        url_path,
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        request_flags);

    if (!h_request) {
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::NetworkError;
            acc.status_message = "Failed to create HTTP request.";
        });
        return;
    }

    nlohmann::json req_json = {
        {"token", token},
        {"gameId", game_id},
        {"pluginVersion", NISMARA_VERSION},
        {"steamId", steam_id}
    };
    const std::string body_str = req_json.dump();

    std::vector<std::pair<std::string, std::string>> extra_headers;
    if (!game_id.empty()) {
        extra_headers.emplace_back("X-Game-Id", game_id);
    }
    if (!steam_id.empty()) {
        extra_headers.emplace_back("X-Steam-Id", steam_id);
    }
    const std::wstring headers = security::BuildSignedHeadersW(
        "POST",
        "/api/tracker/me",
        body_str,
        token,
        NISMARA_VERSION,
        extra_headers,
        ResolveActiveGameLabel(game_id));

    BOOL send_ok = WinHttpSendRequest(
        h_request,
        headers.c_str(),
        static_cast<DWORD>(headers.size()),
        const_cast<char*>(body_str.data()),
        static_cast<DWORD>(body_str.size()),
        static_cast<DWORD>(body_str.size()),
        0);

    if (!send_ok || !WinHttpReceiveResponse(h_request, nullptr)) {
        const DWORD err = GetLastError();
        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);

        TelemetryState::Instance().WriteDriverAccount([err](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::NetworkError;
            acc.status_message =
                "Could not reach Nismara Cloud Server (WinHTTP Error " + std::to_string(err) + ").";
        });
        return;
    }

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    WinHttpQueryHeaders(
        h_request,
        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,
        &status_code,
        &status_size,
        WINHTTP_NO_HEADER_INDEX);

    std::string response_body;
    DWORD bytes_avail = 0;
    while (WinHttpQueryDataAvailable(h_request, &bytes_avail) && bytes_avail > 0) {
        std::vector<char> chunk(bytes_avail);
        DWORD bytes_read = 0;
        if (WinHttpReadData(h_request, chunk.data(), bytes_avail, &bytes_read) && bytes_read > 0) {
            response_body.append(chunk.data(), bytes_read);
        } else {
            break;
        }
    }

    WinHttpCloseHandle(h_request);
    WinHttpCloseHandle(h_connect);
    WinHttpCloseHandle(h_session);

    LogDebugToFile("ExecuteSyncWorker received response: HTTP " + std::to_string(status_code) + ", bytes=" + std::to_string(response_body.size()));

    const auto parsed = nlohmann::json::parse(response_body, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        LogDebugToFile("ExecuteSyncWorker failed to parse JSON response!");
        TelemetryState::Instance().WriteDriverAccount([status_code](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::NetworkError;
            acc.status_message =
                "Invalid JSON response from server (HTTP " + std::to_string(status_code) + ").";
        });
        return;
    }

    const bool success = parsed.value("success", false);
    if (!success || status_code != 200 || !parsed.contains("driver") || !parsed["driver"].is_object()) {
        const std::string err_code = parsed.value("errorCode", "");
        const std::string min_ver = parsed.value("minVersion", "1.0.0");
        const std::string server_msg =
            parsed.value("error", parsed.value("message", "Authentication failed (HTTP " + std::to_string(status_code) + ")."));

        TelemetryState::Instance().WriteDriverAccount([status_code, &server_msg, &err_code, &min_ver](DriverAccountProfile& acc) {
            if (status_code == 426 || err_code == "OUTDATED_VERSION") {
                acc.status = AccountSyncStatus::VersionOutdated;
                acc.is_version_outdated = true;
                acc.required_min_version = min_ver;
                acc.status_message = "UPDATE DIPERLUKAN (v" + min_ver + "): Buka Nismara Companion untuk update.";
            } else if (status_code == 401 || status_code == 403) {
                acc.status = AccountSyncStatus::InvalidToken;
                acc.is_version_outdated = false;
                acc.status_message = server_msg;
            } else {
                acc.status = AccountSyncStatus::NetworkError;
                acc.is_version_outdated = false;
                acc.status_message = server_msg;
            }
        });
        return;
    }

    const auto& drv = parsed["driver"];
    const std::string rpc_client_id = SafeJsonString(parsed, "discordRpcClientId", "");

    TelemetryState::Instance().WriteDriverAccount([&drv, &rpc_client_id](DriverAccountProfile& acc) {
        acc.status = AccountSyncStatus::Authenticated;
        acc.is_version_outdated = false;
        acc.last_sync_timestamp = GetLocalTimeString();
        acc.status_message = "Synced at " + acc.last_sync_timestamp;
        if (!rpc_client_id.empty()) {
            acc.discord_rpc_client_id = rpc_client_id;
        }

        acc.user_id = SafeJsonString(drv, "id", "");
        acc.name = SafeJsonString(drv, "name", "Driver");
        acc.email = SafeJsonString(drv, "email", "");
        acc.image_url = SafeJsonString(drv, "image", "");
        acc.background_url = SafeJsonString(drv, "backgroundUrl", "");
        acc.banner_url = SafeJsonString(drv, "bannerUrl", "");
        acc.discord_id = SafeJsonString(drv, "discordId", "");
        acc.trucky_id = SafeJsonInt64(drv, "truckyId", 0);
        acc.steam_id = SafeJsonString(drv, "steamId", "");
        acc.truckersmp_id = SafeJsonString(drv, "truckersmpId", "");

        acc.discord_role = SafeJsonString(drv, "discordRole", "driver");
        acc.trucky_rank = SafeJsonString(drv, "truckyRank", "Driver");
        acc.trucky_rank_color = SafeJsonString(drv, "truckyRankColor", "#ffffff");
        acc.trucky_role = SafeJsonString(drv, "truckyRole", "Driver");
        acc.trucky_role_color = SafeJsonString(drv, "truckyRoleColor", "#ffffff");

        acc.level = SafeJsonInt32(drv, "level", 1);
        acc.xp = SafeJsonInt64(drv, "xp", 0);
        acc.nc = SafeJsonDouble(drv, "nc", 0.0);
        acc.total_nc = SafeJsonDouble(drv, "totalNc", acc.nc);
        acc.points = SafeJsonInt32(drv, "points", 0);
        acc.penalty_points = SafeJsonInt32(drv, "penaltyPoints", acc.points);
        acc.point_price = SafeJsonInt32(drv, "pointPrice", 3000);
        acc.discount_booster = SafeJsonInt32(drv, "discountBooster", 0);
        acc.discount_nismara_plus = SafeJsonInt32(drv, "discountNismaraPlus", 0);
        acc.total_discount = SafeJsonInt32(drv, "totalDiscount", acc.discount_booster + acc.discount_nismara_plus);
        acc.final_point_price = SafeJsonInt32(drv, "finalPointPrice", std::max(0, acc.point_price - acc.total_discount));
        acc.safebox_tickets = SafeJsonInt32(drv, "safeboxTickets", 0);
        acc.max_penalty_tickets = SafeJsonInt32(drv, "maxPenaltyTickets", 10);
        acc.joined_convoy = SafeJsonInt32(drv, "joinedConvoy", 0);

        acc.is_driver = SafeJsonBool(drv, "isDriver", true);
        acc.is_on_leave = SafeJsonBool(drv, "isOnLeave", false);
        acc.is_booster = SafeJsonBool(drv, "isBooster", false);
        acc.is_guild_member = SafeJsonBool(drv, "isGuildMember", false);
        acc.is_tmp_driver = SafeJsonBool(drv, "isTmpDriver", false);
        acc.is_haulmp_driver = SafeJsonBool(drv, "isHaulmpDriver", false);
        acc.is_best_employee_ets2 = SafeJsonBool(drv, "isBestEmployeeETS2", false);
        acc.is_best_employee_ats = SafeJsonBool(drv, "isBestEmployeeATS", false);

        if (drv.contains("insurance") && drv["insurance"].is_object()) {
            const auto& ins = drv["insurance"];
            acc.insurance_active = SafeJsonBool(ins, "status", false);
            acc.insurance_rating = SafeJsonInt32(ins, "rating", 0);
            acc.insurance_started_at = SafeJsonString(ins, "startedAt", "");
            acc.insurance_expired_at = SafeJsonString(ins, "expiredAt", "");
        }

        if (drv.contains("nismaraplus") && drv["nismaraplus"].is_object()) {
            const auto& np = drv["nismaraplus"];
            acc.nismara_plus_active = SafeJsonBool(np, "status", false);
            acc.nismara_plus_started_at = SafeJsonString(np, "startedAt", "");
            acc.nismara_plus_expired_at = SafeJsonString(np, "expiredAt", "");
        }

        if (drv.contains("ncBoost") && drv["ncBoost"].is_object()) {
            const auto& boost = drv["ncBoost"];
            acc.nc_boost_active = SafeJsonBool(boost, "active", false);
            acc.nc_boost_multiplier = static_cast<float>(SafeJsonDouble(boost, "multiplier", 0.0));
            acc.nc_boost_voucher_title = SafeJsonString(boost, "voucherTitle", "");
            acc.nc_boost_voucher_code = SafeJsonString(boost, "voucherCode", "");
            acc.nc_boost_expired_at = SafeJsonString(boost, "expiredAt", "");
        }

        if (drv.contains("topManager") && drv["topManager"].is_object()) {
            const auto& tm = drv["topManager"];
            acc.top_manager_active = SafeJsonBool(tm, "status", false);
            acc.top_manager_month = SafeJsonString(tm, "month", "");
            acc.top_manager_expired_at = SafeJsonString(tm, "expiredAt", "");
        }

        acc.garage = DriverGarageSummary{};
        if (drv.contains("garage") && drv["garage"].is_object()) {
            const auto& g = drv["garage"];
            acc.garage.has_garage = true;
            acc.garage.status = SafeJsonString(g, "status", "operational");
            acc.garage.fleet_slot = SafeJsonInt32(g, "fleetSlot", 1);
            acc.garage.fleet_slot_used = SafeJsonInt32(g, "fleetSlotUsed", 0);
            acc.garage.fleet_slot_level = SafeJsonInt32(g, "fleetSlotLevel", acc.garage.fleet_slot);
            acc.garage.fuel_stock = SafeJsonDouble(g, "fuelStock", 0.0);
            acc.garage.fuel_capacity = SafeJsonDouble(g, "fuelCapacity", 2000.0);
            const int32_t derived_fuel_level = std::max(
                1, static_cast<int32_t>(std::round((acc.garage.fuel_capacity - 1000.0) / 1000.0)));
            acc.garage.fuel_tank_level = SafeJsonInt32(g, "fuelTankLevel", derived_fuel_level);
            acc.garage.safebox_stock = SafeJsonInt32(g, "safeboxStock", 0);
            acc.garage.safebox_level = SafeJsonInt32(g, "safeboxLevel", 1);
            acc.garage.max_penalty_tickets = SafeJsonInt32(g, "maxPenaltyTickets", 10 + (acc.garage.safebox_level - 1) * 5);

            // Calculate exact Nismara operational cost fallbacks when server response omits them
            double fallback_fleet_op = 0.0;
            for (int32_t i = 2; i <= acc.garage.fleet_slot_level; ++i) {
                const int32_t tier = (i - 1) / 3;
                fallback_fleet_op += 250.0 + (tier * 250.0);
            }
            double fallback_fuel_op = 0.0;
            for (int32_t i = 2; i <= acc.garage.fuel_tank_level; ++i) {
                const int32_t tier = (i - 1) / 5;
                fallback_fuel_op += 200.0 + (tier * 100.0);
            }
            double fallback_safebox_op = 0.0;
            for (int32_t i = 2; i <= acc.garage.safebox_level; ++i) {
                const int32_t tier = (i - 2) / 3;
                fallback_safebox_op += 250.0 + (tier * 150.0);
            }

            if (g.contains("fleet_operational_cost") && g["fleet_operational_cost"].is_number()) {
                acc.garage.fleet_operational_cost = g["fleet_operational_cost"].get<double>();
            } else if (g.contains("fleetOperationalCost") && g["fleetOperationalCost"].is_number()) {
                acc.garage.fleet_operational_cost = g["fleetOperationalCost"].get<double>();
            } else {
                acc.garage.fleet_operational_cost = fallback_fleet_op;
            }

            if (g.contains("fuel_operational_cost") && g["fuel_operational_cost"].is_number()) {
                acc.garage.fuel_operational_cost = g["fuel_operational_cost"].get<double>();
            } else if (g.contains("fuelOperationalCost") && g["fuelOperationalCost"].is_number()) {
                acc.garage.fuel_operational_cost = g["fuelOperationalCost"].get<double>();
            } else {
                acc.garage.fuel_operational_cost = fallback_fuel_op;
            }

            if (g.contains("safebox_operational_cost") && g["safebox_operational_cost"].is_number()) {
                acc.garage.safebox_operational_cost = g["safebox_operational_cost"].get<double>();
            } else if (g.contains("safeboxOperationalCost") && g["safeboxOperationalCost"].is_number()) {
                acc.garage.safebox_operational_cost = g["safeboxOperationalCost"].get<double>();
            } else {
                acc.garage.safebox_operational_cost = fallback_safebox_op;
            }

            const double fallback_total_op =
                acc.garage.fleet_operational_cost + acc.garage.fuel_operational_cost + acc.garage.safebox_operational_cost;
            if (g.contains("operational_cost") && g["operational_cost"].is_number()) {
                acc.garage.operational_cost = g["operational_cost"].get<double>();
            } else if (g.contains("operationalCost") && g["operationalCost"].is_number()) {
                acc.garage.operational_cost = g["operationalCost"].get<double>();
            } else {
                acc.garage.operational_cost = fallback_total_op;
            }

            acc.garage.next_payment_date = SafeJsonString(g, "next_payment_date", SafeJsonString(g, "nextPaymentDate", ""));
        }

        acc.fleets.clear();
        if (drv.contains("fleets") && drv["fleets"].is_array()) {
            for (const auto& item : drv["fleets"]) {
                if (!item.is_object()) {
                    continue;
                }
                DriverFleetVehicle fv;
                fv.id = SafeJsonString(item, "id", "");
                fv.mongo_id = SafeJsonString(item, "mongoId", "");
                fv.fleet_number = SafeJsonString(item, "fleetNumber", "");
                fv.fleet_name = SafeJsonString(item, "fleetName", "");
                fv.custom_name = SafeJsonString(item, "customName", "");
                fv.game_id = SafeJsonString(item, "gameId", "1");
                fv.odometer = SafeJsonDouble(item, "odometer", 0.0);
                fv.wheels = SafeJsonString(item, "wheels", "4x2");
                fv.status = SafeJsonString(item, "status", "active");
                fv.has_insurance = SafeJsonBool(item, "hasInsurance", false);
                fv.maintenance_needed =
                    SafeJsonBool(item, "maintenanceNeeded", SafeJsonBool(item, "maintenance_needed", false));
                fv.is_assigned_driver = SafeJsonBool(item, "isAssignedDriver", true);
                fv.in_game_id = SafeJsonString(item, "inGameId", "");
                fv.model_name = SafeJsonString(item, "modelName", "");
                fv.model_type = SafeJsonString(item, "modelType", "truck");
                fv.photo_url = SafeJsonString(item, "photoUrl", "");
                fv.brand_name = SafeJsonString(item, "brandName", "");

                fv.maintenance_start_date = SafeJsonString(item, "maintenanceStartDate", SafeJsonString(item, "maintenance_start_date", ""));
                fv.maintenance_end_date = SafeJsonString(item, "maintenanceEndDate", SafeJsonString(item, "maintenance_end_date", ""));

                fv.jobs_count = SafeJsonInt32(item, "jobsCount", SafeJsonInt32(item, "jobs_count", 0));
                fv.total_revenue = SafeJsonDouble(item, "totalRevenue", SafeJsonDouble(item, "total_revenue", 0.0));
                fv.total_fuel_used = SafeJsonDouble(item, "totalFuelUsed", SafeJsonDouble(item, "total_fuel_used", 0.0));
                fv.total_damage_cost = SafeJsonDouble(item, "totalDamageCost", SafeJsonDouble(item, "total_damage_cost", 0.0));

                if (item.contains("wear") && item["wear"].is_object()) {
                    const auto& w = item["wear"];
                    fv.unfix_engine = static_cast<float>(SafeJsonDouble(w, "unfixEngine", 0.0));
                    fv.unfix_transmission = static_cast<float>(SafeJsonDouble(w, "unfixTransmission", 0.0));
                    fv.unfix_brakes = static_cast<float>(SafeJsonDouble(w, "unfixBrakes", 0.0));
                    fv.unfix_tires = static_cast<float>(SafeJsonDouble(w, "unfixTires", 0.0));
                }

                if (item.contains("maintenance") && item["maintenance"].is_object()) {
                    const auto& m = item["maintenance"];
                    fv.maint_engine = SafeJsonDouble(m, "engine", 50000.0);
                    fv.maint_tires = SafeJsonDouble(m, "tires", 20000.0);
                    fv.maint_transmission = SafeJsonDouble(m, "transmission", 70000.0);
                    fv.maint_brakes = SafeJsonDouble(m, "brakes", 35000.0);
                }

                if (item.contains("lastMaintenance") && item["lastMaintenance"].is_object()) {
                    const auto& lm = item["lastMaintenance"];
                    fv.last_maint_engine = SafeJsonDouble(lm, "engine", 0.0);
                    fv.last_maint_tires = SafeJsonDouble(lm, "tires", 0.0);
                    fv.last_maint_transmission = SafeJsonDouble(lm, "transmission", 0.0);
                    fv.last_maint_brakes = SafeJsonDouble(lm, "brakes", 0.0);
                } else if (item.contains("last_maintenance") && item["last_maintenance"].is_object()) {
                    const auto& lm = item["last_maintenance"];
                    fv.last_maint_engine = SafeJsonDouble(lm, "engine", 0.0);
                    fv.last_maint_tires = SafeJsonDouble(lm, "tires", 0.0);
                    fv.last_maint_transmission = SafeJsonDouble(lm, "transmission", 0.0);
                    fv.last_maint_brakes = SafeJsonDouble(lm, "brakes", 0.0);
                }

                acc.fleets.push_back(std::move(fv));
            }
        }

        acc.known_store_in_game_ids.clear();
        if (drv.contains("storeVehicleIds") && drv["storeVehicleIds"].is_array()) {
            for (const auto& sid : drv["storeVehicleIds"]) {
                if (sid.is_string()) {
                    std::string val = sid.get<std::string>();
                    if (!val.empty()) {
                        acc.known_store_in_game_ids.push_back(std::move(val));
                    }
                }
            }
        }

        if (drv.contains("storing") && drv["storing"].is_object()) {
            const auto& st = drv["storing"];
            acc.storing_can_access = SafeJsonBool(st, "canAccess", false);
            acc.storing_tier = SafeJsonString(st, "tier", "none");
            acc.storing_open_count = SafeJsonInt32(st, "openOrdersCount", 0);
            acc.storing_has_active = SafeJsonBool(st, "hasActiveOrder", false);
        } else {
            acc.storing_can_access = false;
            acc.storing_tier = "none";
            acc.storing_open_count = 0;
            acc.storing_has_active = false;
        }
    });

    // Store cloud ongoing job candidate for Hybrid Warnet / Multi-PC Cloud Resume
    // (hydrated strictly when SCS SDK confirms the matching contract in the loaded save!)
    CloudOngoingJobResume cloud_oj{};
    if (drv.contains("ongoingJob") && drv["ongoingJob"].is_object()) {
        const auto& oj = drv["ongoingJob"];
        const std::string oj_id = SafeJsonString(oj, "jobId", "");
        if (!oj_id.empty()) {
            cloud_oj.valid = true;
            cloud_oj.job_id = oj_id;
            cloud_oj.client_job_uuid = SafeJsonString(oj, "clientJobUuid", "");
            cloud_oj.game_id = SafeJsonString(oj, "gameId", "1");
            cloud_oj.job_category = SafeJsonString(oj, "jobCategory", "truck");
            cloud_oj.source_city = SafeJsonString(oj, "sourceCity", "");
            cloud_oj.destination_city = SafeJsonString(oj, "destinationCity", "");
            cloud_oj.cargo_id = SafeJsonString(oj, "cargoId", "");
            cloud_oj.cargo_name = SafeJsonString(oj, "cargoName", "");
            cloud_oj.planned_distance_km = static_cast<uint32_t>(std::max(0, SafeJsonInt32(oj, "plannedDistanceKm", 0)));
            cloud_oj.locked_cargo_price = SafeJsonDouble(oj, "lockedCargoPrice", 1.5);
            cloud_oj.is_special_contract = SafeJsonBool(oj, "isSpecialContract", false);
            if (oj.contains("companyReputation") && oj["companyReputation"].is_object()) {
                const auto& cr = oj["companyReputation"];
                cloud_oj.company_rep_available = true;
                cloud_oj.company_rep_score = SafeJsonDouble(cr, "effectiveScore", 0.0);
                cloud_oj.company_rep_tier = SafeJsonInt32(cr, "tier", 1);
                cloud_oj.company_rep_tier_label = SafeJsonString(cr, "tierLabel", "Mitra Baru");
                cloud_oj.company_rep_bonus_pct = SafeJsonDouble(cr, "potentialBonusPct", 0.0);
                if (cr.contains("source") && cr["source"].is_object()) {
                    cloud_oj.company_rep_source_name = SafeJsonString(cr["source"], "name", "");
                    cloud_oj.company_rep_source_score = SafeJsonDouble(cr["source"], "score", 0.0);
                }
                if (cr.contains("destination") && cr["destination"].is_object()) {
                    cloud_oj.company_rep_dest_name = SafeJsonString(cr["destination"], "name", "");
                    cloud_oj.company_rep_dest_score = SafeJsonDouble(cr["destination"], "score", 0.0);
                }
            }
            cloud_oj.started_at_sec = SafeJsonInt64(oj, "startedAtSec", 0);
            cloud_oj.draft_route_url = SafeJsonString(oj, "draftRouteUrl", "");
            cloud_oj.draft_route_points_count = SafeJsonInt32(oj, "draftRoutePointsCount", 0);
            cloud_oj.hardcore_eligible_at_start = SafeJsonBool(oj, "isHardcoreEligibleAtStart", true);
            cloud_oj.hardcore_disqualified = SafeJsonBool(oj, "hardcoreDisqualified", false);
            cloud_oj.hardcore_disqualify_reason = SafeJsonString(oj, "hardcoreDisqualifyReason", "");
            cloud_oj.coach_total_passengers = static_cast<uint32_t>(std::max(0, SafeJsonInt32(oj, "totalPassengers", 0)));
            if (oj.contains("stops") && oj["stops"].is_array() && !oj["stops"].empty()) {
                cloud_oj.coach_stops = DeserializeCoachStops(oj["stops"]);
            }

            if (oj.contains("checkpoint") && oj["checkpoint"].is_object()) {
                const auto& cp = oj["checkpoint"];
                cloud_oj.has_checkpoint = true;
                cloud_oj.driven_distance_km = SafeJsonDouble(cp, "drivenDistanceKm", 0.0);
                cloud_oj.fuel_used_liters = SafeJsonDouble(cp, "fuelUsedLiters", 0.0);
                cloud_oj.max_speed_kmh = static_cast<float>(SafeJsonDouble(cp, "maxSpeedKmh", 0.0));
                cloud_oj.average_speed_kmh = static_cast<float>(SafeJsonDouble(cp, "averageSpeedKmh", 0.0));
                cloud_oj.accum_vehicle_damage = static_cast<float>(SafeJsonDouble(cp, "accumVehicleDamage", 0.0));
                cloud_oj.accum_trailer_damage = static_cast<float>(SafeJsonDouble(cp, "accumTrailerDamage", 0.0));
                cloud_oj.accum_cargo_damage = static_cast<float>(SafeJsonDouble(cp, "accumCargoDamage", 0.0));
                cloud_oj.duration_seconds = SafeJsonInt64(cp, "durationSeconds", 0);
                const int64_t cp_started = SafeJsonInt64(cp, "startedAtSec", 0);
                if (cp_started >= 1700000000) {
                    cloud_oj.started_at_sec = cp_started;
                }
                if (cp.contains("stops") && cp["stops"].is_array() && !cp["stops"].empty()) {
                    cloud_oj.coach_stops = DeserializeCoachStops(cp["stops"]);
                }
                if (cp.contains("currentStage")) {
                    cloud_oj.coach_current_stage = static_cast<uint32_t>(std::max(0, SafeJsonInt32(cp, "currentStage", 0)));
                }
                if (cp.contains("passengerSatisfaction")) {
                    cloud_oj.coach_satisfaction = std::clamp(static_cast<float>(SafeJsonDouble(cp, "passengerSatisfaction", 100.0)) / 100.0f, 0.0f, 1.0f);
                }
                if (cp.contains("minPassengerSatisfaction")) {
                    cloud_oj.coach_min_satisfaction = std::clamp(static_cast<float>(SafeJsonDouble(cp, "minPassengerSatisfaction", 100.0)) / 100.0f, 0.0f, 1.0f);
                }
                if (cp.contains("speedCompliance") && cp["speedCompliance"].is_object()) {
                    const auto& sc = cp["speedCompliance"];
                    cloud_oj.sustained_race_miles = SafeJsonBool(sc, "sustainedRaceMiles", false);
                    cloud_oj.sustained_invalid_stats = SafeJsonBool(sc, "sustainedInvalidStats", false);
                    cloud_oj.max_continuous_overspeed_sec = static_cast<float>(SafeJsonDouble(sc, "maxRaceStreakSec", SafeJsonDouble(sc, "maxContinuousOverspeedSec", 0.0)));
                    cloud_oj.max_continuous_invalid_sec = static_cast<float>(SafeJsonDouble(sc, "maxInvalidStreakSec", SafeJsonDouble(sc, "maxContinuousInvalidSec", 0.0)));
                }
                if (cp.contains("comfort") && cp["comfort"].is_object()) {
                    const auto& cf = cp["comfort"];
                    cloud_oj.comfort_score = static_cast<float>(SafeJsonDouble(cf, "comfortScore", 100.0));
                    cloud_oj.max_lateral_g = static_cast<float>(SafeJsonDouble(cf, "maxLateralG", 0.0));
                    cloud_oj.max_braking_g = static_cast<float>(SafeJsonDouble(cf, "maxBrakingG", 0.0));
                    cloud_oj.harsh_braking_count = SafeJsonInt32(cf, "harshBrakingCount", 0);
                    cloud_oj.sharp_turn_count = SafeJsonInt32(cf, "sharpTurnCount", 0);
                    cloud_oj.hard_accel_count = SafeJsonInt32(cf, "hardAccelCount", 0);
                }
                if (SafeJsonBool(cp, "hardcoreDisqualified", false)) {
                    cloud_oj.hardcore_disqualified = true;
                    const std::string cp_hc_r = SafeJsonString(cp, "hardcoreDisqualifyReason", "");
                    if (!cp_hc_r.empty()) cloud_oj.hardcore_disqualify_reason = cp_hc_r;
                }
                if (cp.contains("fines") && cp["fines"].is_array()) {
                    for (const auto& item : cp["fines"]) {
                        if (item.is_object()) {
                            std::string off = SafeJsonString(item, "offence", "police_fine");
                            int64_t amt = SafeJsonInt64(item, "amount", 0);
                            if (amt > 0) cloud_oj.fines.emplace_back(off, amt);
                        }
                    }
                }
                if (cp.contains("incidents") && cp["incidents"].is_array()) {
                    cloud_oj.incidents = DeserializeIncidentsJson(cp["incidents"]);
                }
            }
        }
    }

    TelemetryState::Instance().Write([&cloud_oj](TelemetrySnapshot& s) {
        s.cloud_ongoing_job = cloud_oj;
        if (s.job_active && cloud_oj.valid && s.active_job_db_id == cloud_oj.job_id) {
            if (!cloud_oj.draft_route_url.empty() && s.active_job_draft_route_url.empty()) {
                s.active_job_draft_route_url = cloud_oj.draft_route_url;
            }
            if (cloud_oj.company_rep_available && !s.company_rep_available) {
                s.company_rep_available = true;
                s.company_rep_score = cloud_oj.company_rep_score;
                s.company_rep_tier = cloud_oj.company_rep_tier;
                s.company_rep_tier_label = cloud_oj.company_rep_tier_label;
                s.company_rep_bonus_pct = cloud_oj.company_rep_bonus_pct;
                s.company_rep_source_name = cloud_oj.company_rep_source_name;
                s.company_rep_source_score = cloud_oj.company_rep_source_score;
                s.company_rep_dest_name = cloud_oj.company_rep_dest_name;
                s.company_rep_dest_score = cloud_oj.company_rep_dest_score;
            }
        }
    });

    // Immediately match the driver's synced fleets against the currently driven in-game vehicle
    TelemetryState::Instance().MatchActiveFleet();
    DiscordRpc::Instance().NotifyStateChanged();

    const auto acc_check = TelemetryState::Instance().GetDriverAccount();
    LogDebugToFile("ExecuteSyncWorker finished: driver='" + acc_check.name +
                   "', fleets=" + std::to_string(acc_check.fleets.size()) +
                   ", garage.has=" + (acc_check.garage.has_garage ? "1" : "0") +
                   ", garage.slots=" + std::to_string(acc_check.garage.fleet_slot) +
                   ", garage.fuel=" + std::to_string(acc_check.garage.fuel_stock));
    } catch (const std::exception& ex) {
        LogDebugToFile(std::string("ExecuteSyncWorker std::exception: ") + ex.what());
        TelemetryState::Instance().WriteDriverAccount([&ex](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::NetworkError;
            acc.status_message = std::string("Sync Error: ") + ex.what();
        });
    } catch (...) {
        LogDebugToFile("ExecuteSyncWorker unknown exception caught");
        TelemetryState::Instance().WriteDriverAccount([](DriverAccountProfile& acc) {
            acc.status = AccountSyncStatus::NetworkError;
            acc.status_message = "Unexpected error while synchronizing profile.";
        });
    }
}

void ApiClient::ExecuteWallpaperDownloadWorker(
    std::string url,
    bool apply_lockscreen,
    bool apply_homescreen) {
    struct ScopeGuard {
        std::atomic<bool>& flag;
        ~ScopeGuard() { flag.store(false); }
    } guard{is_downloading_wallpaper_};

    try {
        const std::wstring wide_url = Utf8ToWide(url);

        URL_COMPONENTS url_comp = {};
        url_comp.dwStructSize = sizeof(url_comp);

        wchar_t host_name[256] = {0};
        wchar_t url_path[2048] = {0};
        url_comp.lpszHostName = host_name;
        url_comp.dwHostNameLength = static_cast<DWORD>(std::size(host_name));
        url_comp.lpszUrlPath = url_path;
        url_comp.dwUrlPathLength = static_cast<DWORD>(std::size(url_path));

        if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0, &url_comp)) {
            SetWallpaperStatus("Tautan gambar tidak valid.");
            return;
        }

        if (url_comp.nScheme != INTERNET_SCHEME_HTTPS) {
            SetWallpaperStatus("Gunakan tautan gambar yang diawali https://");
            return;
        }

        std::wstring host_lower(host_name);
        std::transform(host_lower.begin(), host_lower.end(), host_lower.begin(), ::towlower);
        if (host_lower.empty() ||
            host_lower == L"localhost" ||
            host_lower == L"::1" ||
            host_lower == L"[::1]" ||
            host_lower.rfind(L"127.", 0) == 0 ||
            host_lower.rfind(L"10.", 0) == 0 ||
            host_lower.rfind(L"192.168.", 0) == 0 ||
            host_lower.rfind(L"169.254.", 0) == 0) {
            SetWallpaperStatus("Alamat gambar lokal tidak diizinkan.");
            return;
        }

        HINTERNET h_session = WinHttpOpen(
            L"NismaraTracker/1.0 (Windows x64; Wallpaper Fetcher)",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);

        if (!h_session) {
            SetWallpaperStatus("Gagal menyiapkan koneksi unduhan.");
            return;
        }

        WinHttpSetTimeouts(h_session, 6000, 6000, 15000, 15000);

        HINTERNET h_connect = WinHttpConnect(h_session, host_name, url_comp.nPort, 0);
        if (!h_connect) {
            WinHttpCloseHandle(h_session);
            SetWallpaperStatus("Tidak dapat terhubung ke alamat gambar.");
            return;
        }

        HINTERNET h_request = WinHttpOpenRequest(
            h_connect,
            L"GET",
            url_path,
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE);

        if (!h_request) {
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            SetWallpaperStatus("Gagal memulai unduhan gambar.");
            return;
        }

        if (!WinHttpSendRequest(h_request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(h_request, nullptr)) {
            const DWORD err = GetLastError();
            WinHttpCloseHandle(h_request);
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            Logger::Instance().Warn("WALLPAPER", "Failed to download wallpaper URL (err=" + std::to_string(err) + ")");
            SetWallpaperStatus("Gagal mengunduh gambar. Periksa koneksi atau tautan.");
            return;
        }

        DWORD status_code = 0;
        DWORD status_size = sizeof(status_code);
        WinHttpQueryHeaders(
            h_request,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status_code,
            &status_size,
            WINHTTP_NO_HEADER_INDEX);

        if (status_code != 200) {
            WinHttpCloseHandle(h_request);
            WinHttpCloseHandle(h_connect);
            WinHttpCloseHandle(h_session);
            Logger::Instance().Warn("WALLPAPER", "Image URL returned HTTP " + std::to_string(status_code));
            SetWallpaperStatus("Gambar tidak ditemukan atau tautan sudah tidak aktif.");
            return;
        }

        constexpr size_t kMaxImageBytes = 10 * 1024 * 1024; // 10 MB limit
        std::vector<uint8_t> image_bytes;
        bool exceeded_limit = false;
        DWORD bytes_avail = 0;
        while (WinHttpQueryDataAvailable(h_request, &bytes_avail) && bytes_avail > 0) {
            if (image_bytes.size() + bytes_avail > kMaxImageBytes) {
                exceeded_limit = true;
                break;
            }
            std::vector<uint8_t> chunk(bytes_avail);
            DWORD bytes_read = 0;
            if (WinHttpReadData(h_request, chunk.data(), bytes_avail, &bytes_read) && bytes_read > 0) {
                image_bytes.insert(image_bytes.end(), chunk.begin(), chunk.begin() + bytes_read);
            } else {
                break;
            }
        }

        WinHttpCloseHandle(h_request);
        WinHttpCloseHandle(h_connect);
        WinHttpCloseHandle(h_session);

        if (exceeded_limit) {
            SetWallpaperStatus("Ukuran gambar terlalu besar (maksimal 10 MB).");
            return;
        }

        if (image_bytes.size() < 16) {
            SetWallpaperStatus("File dari tautan bukan gambar yang valid.");
            return;
        }

        // Verify authentic image magic bytes (PNG, JPEG, WebP)
        std::string detected_ext;
        if (image_bytes.size() >= 8 &&
            image_bytes[0] == 0x89 && image_bytes[1] == 0x50 &&
            image_bytes[2] == 0x4E && image_bytes[3] == 0x47 &&
            image_bytes[4] == 0x0D && image_bytes[5] == 0x0A &&
            image_bytes[6] == 0x1A && image_bytes[7] == 0x0A) {
            detected_ext = ".png";
        } else if (image_bytes.size() >= 3 &&
                   image_bytes[0] == 0xFF && image_bytes[1] == 0xD8 && image_bytes[2] == 0xFF) {
            detected_ext = ".jpg";
        } else if (image_bytes.size() >= 12 &&
                   image_bytes[0] == 'R' && image_bytes[1] == 'I' &&
                   image_bytes[2] == 'F' && image_bytes[3] == 'F' &&
                   image_bytes[8] == 'W' && image_bytes[9] == 'E' &&
                   image_bytes[10] == 'B' && image_bytes[11] == 'P') {
            detected_ext = ".webp";
        } else {
            SetWallpaperStatus("Format gambar harus PNG, JPG, atau WebP.");
            return;
        }

        const auto epoch_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count();
        const std::string filename = "wp_" + std::to_string(epoch_ms) + detected_ext;
        const auto dir = ConfigManager::Instance().GetWallpapersDirectory();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const auto out_path = dir / filename;

        std::ofstream out_file(out_path, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!out_file.is_open()) {
            SetWallpaperStatus("Gagal menyimpan gambar ke penyimpanan lokal.");
            return;
        }

        out_file.write(reinterpret_cast<const char*>(image_bytes.data()), static_cast<std::streamsize>(image_bytes.size()));
        out_file.flush();
        out_file.close();

        if (apply_lockscreen) {
            ConfigManager::Instance().SetLockscreenWallpaper(filename);
        }
        if (apply_homescreen) {
            ConfigManager::Instance().SetHomescreenWallpaper(filename);
        }
        ConfigManager::Instance().Save();
        nismara::ui::TextureManager::Instance().RequestReload();

        Logger::Instance().Info(
            "WALLPAPER",
            "Saved wallpaper " + filename + " (" + std::to_string(image_bytes.size()) + " bytes)");
        SetWallpaperStatus("Wallpaper berhasil diunduh dan dipasang!");
    } catch (...) {
        SetWallpaperStatus("Gagal mengunduh gambar. Coba lagi.");
    }
}

} // namespace nismara::core
