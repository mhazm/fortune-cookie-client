#include "core/local_job_vault.hpp"

#include "core/client_security.hpp"
#include "core/config_manager.hpp"
#include "core/logger.hpp"

#ifndef NISMARA_VERSION
#define NISMARA_VERSION "1.0.12-beta"
#endif

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <sstream>

#include "json.hpp"

namespace nismara::core {

namespace {

using json = nlohmann::json;

template <typename T>
T SafeJsonNum(const json& obj, const char* key, T fallback) {
    if (!obj.is_object() || !obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_number()) {
        try {
            return v.get<T>();
        } catch (...) {
            return fallback;
        }
    }
    return fallback;
}

std::string SafeJsonStr(const json& obj, const char* key, const std::string& fallback = "") {
    if (!obj.is_object() || !obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_string()) {
        return v.get<std::string>();
    }
    return fallback;
}

bool SafeJsonBool(const json& obj, const char* key, bool fallback = false) {
    if (!obj.is_object() || !obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_boolean()) {
        return v.get<bool>();
    }
    if (v.is_number_integer()) {
        return v.get<int64_t>() != 0;
    }
    return fallback;
}

int64_t CurrentUnixSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

json SerializeCoachStops(const std::vector<CoachStopInfo>& stops) {
    json arr = json::array();
    for (const auto& s : stops) {
        arr.push_back({
            {"progressive", s.progressive},
            {"isLastStop", s.is_last_stop},
            {"inGameId", s.in_game_id},
            {"name", s.name},
            {"type", s.type},
            {"typeName", s.type_name},
            {"passengersIn", s.passengers_in},
            {"passengersOut", s.passengers_out},
            {"drivenDistanceKm", std::round(s.driven_distance_km * 10.0) / 10.0},
            {"plannedDistanceKm", s.planned_distance_km},
            {"inGameTimeEnd", s.in_game_time_end},
            {"realTimeEnd", s.real_time_end},
            {"departurePlanned", s.departure_planned},
            {"departureActual", s.departure_actual},
            {"arrivalPlanned", s.arrival_planned},
            {"arrivalActual", s.arrival_actual},
            {"delayMinutes", s.delay_minutes},
            {"onTime", s.on_time},
            {"satisfactionAtStop", s.satisfaction_at_stop},
        });
    }
    return arr;
}

std::vector<CoachStopInfo> DeserializeCoachStops(const json& arr) {
    std::vector<CoachStopInfo> out;
    if (!arr.is_array()) return out;
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        CoachStopInfo s{};
        s.progressive = SafeJsonNum<uint32_t>(item, "progressive", 0);
        s.is_last_stop = SafeJsonBool(item, "isLastStop", false);
        s.in_game_id = SafeJsonStr(item, "inGameId");
        s.name = SafeJsonStr(item, "name");
        s.type = SafeJsonStr(item, "type", "city");
        s.type_name = SafeJsonStr(item, "typeName", "City");
        s.passengers_in = SafeJsonNum<uint32_t>(item, "passengersIn", 0);
        s.passengers_out = SafeJsonNum<uint32_t>(item, "passengersOut", 0);
        s.driven_distance_km = SafeJsonNum<float>(item, "drivenDistanceKm", 0.0f);
        s.planned_distance_km = SafeJsonNum<uint32_t>(item, "plannedDistanceKm", 0);
        s.in_game_time_end = SafeJsonNum<int64_t>(item, "inGameTimeEnd", 0);
        s.real_time_end = SafeJsonStr(item, "realTimeEnd");
        s.departure_planned = SafeJsonNum<uint32_t>(item, "departurePlanned", 0);
        s.departure_actual = SafeJsonNum<uint32_t>(item, "departureActual", 0);
        s.arrival_planned = SafeJsonNum<uint32_t>(item, "arrivalPlanned", 0);
        s.arrival_actual = SafeJsonNum<uint32_t>(item, "arrivalActual", 0);
        s.delay_minutes = SafeJsonNum<int32_t>(item, "delayMinutes", 0);
        s.on_time = SafeJsonBool(item, "onTime", true);
        s.satisfaction_at_stop = SafeJsonNum<float>(item, "satisfactionAtStop", -1.0f);
        out.push_back(std::move(s));
    }
    return out;
}

json SerializeFines(const std::vector<std::pair<std::string, int64_t>>& fines) {
    json arr = json::array();
    for (const auto& [offence, amount] : fines) {
        arr.push_back({
            {"offence", offence},
            {"amount", amount},
        });
    }
    return arr;
}

std::vector<std::pair<std::string, int64_t>> DeserializeFines(const json& arr) {
    std::vector<std::pair<std::string, int64_t>> out;
    if (!arr.is_array()) return out;
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        const std::string off = SafeJsonStr(item, "offence", "police_fine");
        const int64_t amt = SafeJsonNum<int64_t>(item, "amount", 0);
        if (amt > 0) {
            out.emplace_back(off, amt);
        }
    }
    return out;
}

json SerializeIncidents(const std::vector<JobIncidentEvent>& incidents) {
    json arr = json::array();
    for (const auto& ev : incidents) {
        if (ev.event_type == "collision") {
            arr.push_back({
                {"event_type", "collision"},
                {"created_at", ev.created_at},
                {"x", ev.x},
                {"z", ev.z},
                {"attributes", {
                    {"damage", {
                        {"totalDamageDifference", std::round(ev.total_damage_diff * 10.0) / 10.0},
                        {"chassisDamage", std::round(ev.chassis_damage * 10.0) / 10.0},
                        {"trailersDamage", std::round(ev.trailers_damage * 10.0) / 10.0},
                        {"cargoDamage", std::round(ev.cargo_damage * 10.0) / 10.0},
                    }},
                }},
            });
        } else if (ev.event_type == "fined") {
            arr.push_back({
                {"event_type", "fined"},
                {"created_at", ev.created_at},
                {"x", ev.x},
                {"z", ev.z},
                {"attributes", {
                    {"offence", ev.offence},
                    {"amount", ev.fine_amount},
                }},
            });
        }
    }
    return arr;
}

std::vector<JobIncidentEvent> DeserializeIncidents(const json& arr) {
    std::vector<JobIncidentEvent> out;
    if (!arr.is_array()) return out;
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        JobIncidentEvent ev{};
        ev.event_type = SafeJsonStr(item, "event_type");
        ev.created_at = SafeJsonStr(item, "created_at");
        ev.x = SafeJsonNum<int32_t>(item, "x", 0);
        ev.z = SafeJsonNum<int32_t>(item, "z", 0);
        if (item.contains("attributes") && item["attributes"].is_object()) {
            const auto& attrs = item["attributes"];
            if (ev.event_type == "collision" && attrs.contains("damage") && attrs["damage"].is_object()) {
                const auto& dmg = attrs["damage"];
                ev.total_damage_diff = SafeJsonNum<float>(dmg, "totalDamageDifference", 0.0f);
                ev.chassis_damage = SafeJsonNum<float>(dmg, "chassisDamage", 0.0f);
                ev.trailers_damage = SafeJsonNum<float>(dmg, "trailersDamage", 0.0f);
                ev.cargo_damage = SafeJsonNum<float>(dmg, "cargoDamage", 0.0f);
            } else if (ev.event_type == "fined") {
                ev.offence = SafeJsonStr(attrs, "offence", "police_fine");
                ev.fine_amount = SafeJsonNum<int64_t>(attrs, "amount", 0);
            }
        }
        if (ev.event_type == "collision" || ev.event_type == "fined") {
            out.push_back(std::move(ev));
        }
    }
    return out;
}

json SerializeRoutePoints(const std::vector<RoutePoint>& points) {
    json arr = json::array();
    for (const auto& pt : points) {
        arr.push_back({{"x", pt.x}, {"z", pt.z}, {"spd", pt.spd}});
    }
    return arr;
}

std::vector<RoutePoint> DeserializeRoutePoints(const json& arr) {
    std::vector<RoutePoint> out;
    if (!arr.is_array()) return out;
    out.reserve(arr.size());
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        RoutePoint pt{};
        pt.x = SafeJsonNum<int32_t>(item, "x", 0);
        pt.z = SafeJsonNum<int32_t>(item, "z", 0);
        pt.spd = static_cast<uint8_t>(std::clamp<int32_t>(SafeJsonNum<int32_t>(item, "spd", 0), 0, 255));
        out.push_back(pt);
    }
    return out;
}

std::string NormalizeMarketTypeForVault(const std::string& raw, bool is_coach, bool is_car) {
    if (is_coach) {
        if (raw == "bus_quick_job") return "Bus Quick Job";
        if (raw == "bus_tourist_job") return "Bus Tourist Job";
        if (raw == "bus_company_job") return "Bus Company Job";
        if (!raw.empty()) return raw;
        return "Bus Company Job";
    }
    if (is_car) {
        if (raw == "car_quick_job") return "Car Quick Job";
        if (raw == "dispatch_job") return "Dispatch Job";
        if (!raw.empty()) return raw;
        return "Car Quick Job";
    }
    if (raw == "cargo_market") return "Cargo Market";
    if (raw == "quick_job") return "Quick Job";
    if (raw == "freight_market") return "Freight Market";
    if (raw == "external_contracts") return "External Contracts";
    if (raw == "external_market") return "External Market";
    return raw.empty() ? "Freight Market" : raw;
}

} // namespace

// ============================================================================
// ScopedOutboxSyncLock (Cross-Process Mutex)
// ============================================================================

ScopedOutboxSyncLock::ScopedOutboxSyncLock() {
    HANDLE h = CreateMutexW(nullptr, FALSE, L"Global\\NismaraOutboxSyncLock");
    if (!h) {
        h = CreateMutexW(nullptr, FALSE, L"Local\\NismaraOutboxSyncLock");
    }
    if (h) {
        const DWORD wait_res = WaitForSingleObject(h, 0);
        if (wait_res == WAIT_OBJECT_0 || wait_res == WAIT_ABANDONED) {
            handle_ = h;
            locked_ = true;
        } else {
            CloseHandle(h);
        }
    }
}

ScopedOutboxSyncLock::~ScopedOutboxSyncLock() {
    if (handle_) {
        if (locked_) {
            ReleaseMutex(static_cast<HANDLE>(handle_));
        }
        CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
        locked_ = false;
    }
}

// ============================================================================
// LocalJobVault Implementation
// ============================================================================

LocalJobVault& LocalJobVault::Instance() {
    static LocalJobVault instance;
    return instance;
}

std::string LocalJobVault::NormalizeGameIdStr(const std::string& raw) {
    if (raw == "2" || raw == "ats" || raw == "amtrucks" || raw == "ATS") {
        return "2";
    }
    return "1";
}

std::filesystem::path LocalJobVault::GetActiveJobPath(const std::string& game_id_str) {
    const auto dir = ConfigManager::Instance().GetJobsVaultDirectory();
    if (dir.empty()) return {};
    const std::wstring filename = (game_id_str == "2") ? L"active_ats.nsmjob" : L"active_ets2.nsmjob";
    return dir / filename;
}

bool LocalJobVault::AtomicWriteSealedFile(const std::filesystem::path& target_path, const std::string& content) {
    if (target_path.empty() || content.empty()) return false;
    try {
        std::error_code ec;
        std::filesystem::create_directories(target_path.parent_path(), ec);

        std::filesystem::path tmp_path = target_path;
        tmp_path += L".tmp";

        HANDLE h_file = CreateFileW(
            tmp_path.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (h_file == INVALID_HANDLE_VALUE) {
            return false;
        }

        const char* ptr = content.data();
        size_t remaining = content.size();
        bool write_ok = true;
        while (remaining > 0) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 1024 * 1024));
            DWORD written = 0;
            if (!WriteFile(h_file, ptr, chunk, &written, nullptr) || written != chunk) {
                write_ok = false;
                break;
            }
            ptr += written;
            remaining -= written;
        }

        if (write_ok) {
            FlushFileBuffers(h_file);
        }
        CloseHandle(h_file);

        if (!write_ok) {
            DeleteFileW(tmp_path.c_str());
            return false;
        }

        if (!MoveFileExW(
                tmp_path.c_str(),
                target_path.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp_path.c_str());
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool LocalJobVault::ReadFileToString(const std::filesystem::path& file_path, std::string& out_content) {
    out_content.clear();
    try {
        std::ifstream file(file_path, std::ios::in | std::ios::binary);
        if (!file.is_open()) return false;
        std::ostringstream ss;
        ss << file.rdbuf();
        out_content = ss.str();
        while (!out_content.empty() &&
               (out_content.back() == '\n' || out_content.back() == '\r' || out_content.back() == ' ')) {
            out_content.pop_back();
        }
        return !out_content.empty();
    } catch (...) {
        return false;
    }
}

int64_t LocalJobVault::ComputeCurrentMonoDeltaMsLocked() const {
    const uint64_t now_mono = GetTickCount64();
    const uint64_t session_elapsed =
        (now_mono >= active_.session_mono_origin_ms) ? (now_mono - active_.session_mono_origin_ms) : 0ULL;
    const int64_t candidate = active_.accumulated_mono_ms + static_cast<int64_t>(session_elapsed);
    return std::max(active_.last_mono_delta_ms, candidate);
}

bool LocalJobVault::PersistActiveStateLocked(const TelemetrySnapshot& snap, const std::string& driver_token) {
    if (!active_.active || driver_token.empty()) return false;

    try {
        json segs = json::array();
        for (const auto& s : active_.segments) {
            segs.push_back({
                {"seq", s.seq},
                {"monoDeltaMs", s.mono_delta_ms},
                {"drivenKm10", s.driven_km_10},
                {"fuelL10", s.fuel_l_10},
                {"maxSpd", s.max_spd},
                {"dmgVeh", s.dmg_veh},
                {"dmgTrl", s.dmg_trl},
                {"dmgCrg", s.dmg_crg},
                {"finesCount", s.fines_count},
                {"hcDisq", s.hc_disq},
                {"hash", s.hash},
            });
        }

        const int64_t mono_now = ComputeCurrentMonoDeltaMsLocked();

        json doc = {
            {"vaultVersion", 1},
            {"clientJobUuid", active_.client_job_uuid},
            {"serverJobId", active_.server_job_id},
            {"resumedFromCloud", active_.resumed_from_cloud},
            {"draftRouteUrl", active_.draft_route_url},
            {"gameId", active_.game_id},
            {"gameMode", active_.game_mode},
            {"marketType", active_.market_type},
            {"jobCategory", active_.job_category},
            {"coachRouteFingerprint", active_.coach_route_fingerprint},
            {"sourceCity", active_.source_city},
            {"destinationCity", active_.destination_city},
            {"sourceCompany", active_.source_company},
            {"destinationCompany", active_.destination_company},
            {"cargoId", active_.cargo_id},
            {"cargoName", active_.cargo_name},
            {"cargoMassTons", active_.cargo_mass_tons},
            {"plannedDistanceKm", active_.planned_distance_km},
            {"vehicleBrand", active_.vehicle_brand},
            {"vehicleModel", active_.vehicle_model},
            {"vehicleInGameId", active_.vehicle_in_game_id},
            {"fleetNumber", active_.fleet_number},
            {"hardcoreEligibleAtStart", active_.hardcore_eligible_at_start},
            {"hasForbiddenMods", active_.has_forbidden_mods},
            {"forbiddenModsSummary", active_.forbidden_mods_summary},
            {"hardcoreSettings", {
                {"trafficOk", active_.hc_traffic_ok},
                {"fatigueOk", active_.hc_fatigue_ok},
                {"policeOk", active_.hc_police_ok},
                {"parkingOk", active_.hc_parking_ok},
                {"roadEventsOk", active_.hc_road_events_ok},
                {"rainProbOk", active_.hc_rain_prob_ok},
                {"advancedCouplingOk", active_.hc_advanced_coupling_ok},
                {"fuelSimOk", active_.hc_fuel_simulation_ok},
                {"airBrakeOk", active_.hc_air_brake_ok},
            }},
            {"chain", {
                {"version", 1},
                {"tokenSha256", active_.token_sha256},
                {"startedAtSec", active_.started_at_sec},
                {"startMonoMs", active_.start_mono_ms},
                {"accumulatedMonoMs", mono_now},
                {"genesisHash", active_.genesis_hash},
                {"lastHash", active_.last_hash},
                {"segments", segs},
                {"highWater", {
                    {"monoDeltaMs", active_.last_mono_delta_ms},
                    {"drivenKm10", active_.last_driven_km_10},
                    {"fuelL10", active_.last_fuel_l_10},
                    {"maxSpd", active_.last_max_spd},
                    {"dmgVeh", active_.last_dmg_veh},
                    {"dmgTrl", active_.last_dmg_trl},
                    {"dmgCrg", active_.last_dmg_crg},
                    {"finesCount", active_.last_fines_count},
                    {"hcDisq", active_.last_hc_disq},
                }},
            }},
            {"state", {
                {"drivenDistanceKm", static_cast<double>(active_.last_driven_km_10) / 10.0},
                {"fuelUsedLiters", static_cast<double>(active_.last_fuel_l_10) / 10.0},
                {"maxSpeedKmh", static_cast<float>(active_.last_max_spd)},
                {"averageSpeedKmh", snap.job_average_speed_kmh},
                {"accumVehicleDamage", static_cast<float>(active_.last_dmg_veh) / 100.0f},
                {"accumTrailerDamage", static_cast<float>(active_.last_dmg_trl) / 100.0f},
                {"accumCargoDamage", static_cast<float>(active_.last_dmg_crg) / 100.0f},
                {"durationSeconds", std::max<int64_t>(1, mono_now / 1000)},
                {"hardcoreDisqualified", active_.last_hc_disq != 0},
                {"hardcoreDisqualifyReason", snap.hardcore_disqualify_reason},
                {"speedingSeconds", snap.hardcore_speeding_seconds},
                {"sustainedRaceMiles", snap.sustained_race_miles},
                {"sustainedInvalidStats", snap.sustained_invalid_stats},
                {"maxContinuousOverspeedSec", snap.max_continuous_overspeed_sec},
                {"maxContinuousInvalidSec", snap.max_continuous_invalid_sec},
                {"comfortScore", snap.comfort_score},
                {"maxLateralG", snap.max_lateral_g},
                {"maxBrakingG", snap.max_braking_g},
                {"harshBrakingCount", snap.harsh_braking_count},
                {"sharpTurnCount", snap.sharp_turn_count},
                {"hardAccelCount", snap.hard_accel_count},
                {"coachCurrentStage", snap.coach_current_stage},
                {"coachSatisfaction", snap.coach_satisfaction},
                {"coachMinSatisfaction", snap.coach_min_satisfaction},
                {"coachStops", SerializeCoachStops(snap.coach_stops)},
                {"fines", SerializeFines(snap.job_fines)},
                {"incidents", SerializeIncidents(snap.job_incidents)},
                {"routePath", SerializeRoutePoints(snap.job_route_points)},
            }},
        };

        std::string sealed;
        if (!security::SealJobVaultBlob(doc.dump(), driver_token, sealed)) {
            return false;
        }
        return AtomicWriteSealedFile(GetActiveJobPath(active_.game_id), sealed);
    } catch (...) {
        return false;
    }
}

bool LocalJobVault::TryResumeActiveJob(
    const TelemetrySnapshot& snap,
    const std::string& driver_token,
    LocalVaultResumeData& out_resume) {
    if (driver_token.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    const std::string game_id_str = NormalizeGameIdStr(snap.game_id);
    const auto path = GetActiveJobPath(game_id_str);
    std::error_code ec;
    if (path.empty() || !std::filesystem::exists(path, ec)) {
        return false;
    }

    std::string sealed;
    if (!ReadFileToString(path, sealed)) {
        return false;
    }

    std::string plaintext;
    if (!security::UnsealJobVaultBlob(sealed, driver_token, plaintext)) {
        Logger::Instance().Warn("VAULT", "Active job vault failed MAC/decryption check; ignoring stale file.");
        return false;
    }

    try {
        const json doc = json::parse(plaintext);
        if (!doc.is_object() || SafeJsonNum<int>(doc, "vaultVersion", 0) != 1) {
            return false;
        }

        const std::string stored_cat_raw = SafeJsonStr(doc, "jobCategory", "truck");
        const std::string stored_cat = (stored_cat_raw == "coach" || stored_cat_raw == "car") ? stored_cat_raw : "truck";
        const std::string snap_cat = (snap.job_category == "coach" || snap.job_category == "car") ? snap.job_category : "truck";
        if (snap_cat != stored_cat) {
            return false;
        }
        const bool snap_is_coach = (snap_cat == "coach");

        bool matched = false;
        if (snap_is_coach) {
            const std::string stored_fp = SafeJsonStr(doc, "coachRouteFingerprint");
            if (!snap.coach_route_fingerprint.empty() && !stored_fp.empty()) {
                matched = (snap.coach_route_fingerprint == stored_fp);
            } else {
                matched = (SafeJsonStr(doc, "sourceCity") == snap.origin_city &&
                           SafeJsonStr(doc, "destinationCity") == snap.destination_city);
            }
        } else {
            matched = (SafeJsonStr(doc, "sourceCity") == snap.origin_city &&
                       SafeJsonStr(doc, "destinationCity") == snap.destination_city &&
                       SafeJsonStr(doc, "cargoId") == snap.cargo_id);
        }

        if (!matched) {
            return false;
        }

        const auto& chain_obj = doc["chain"];
        const auto& state_obj = doc["state"];
        if (!chain_obj.is_object() || !state_obj.is_object()) {
            return false;
        }

        // Verify token hash matches current driver token
        const std::string expected_token_sha = security::ComputeSha256Hex(driver_token);
        if (SafeJsonStr(chain_obj, "tokenSha256") != expected_token_sha) {
            return false;
        }

        ActiveState restored{};
        restored.active = true;
        restored.client_job_uuid = SafeJsonStr(doc, "clientJobUuid");
        restored.server_job_id = SafeJsonStr(doc, "serverJobId");
        restored.resumed_from_cloud = SafeJsonBool(doc, "resumedFromCloud", false);
        restored.draft_route_url = SafeJsonStr(doc, "draftRouteUrl");
        restored.game_id = game_id_str;
        restored.game_mode = SafeJsonStr(doc, "gameMode", "sp");
        restored.market_type = SafeJsonStr(doc, "marketType", "Freight Market");
        restored.job_category = stored_cat;
        restored.coach_route_fingerprint = SafeJsonStr(doc, "coachRouteFingerprint");
        restored.source_city = SafeJsonStr(doc, "sourceCity");
        restored.destination_city = SafeJsonStr(doc, "destinationCity");
        restored.source_company = SafeJsonStr(doc, "sourceCompany");
        restored.destination_company = SafeJsonStr(doc, "destinationCompany");
        restored.cargo_id = SafeJsonStr(doc, "cargoId");
        restored.cargo_name = SafeJsonStr(doc, "cargoName");
        restored.cargo_mass_tons = SafeJsonNum<float>(doc, "cargoMassTons", 0.0f);
        restored.planned_distance_km = SafeJsonNum<uint32_t>(doc, "plannedDistanceKm", 0);
        restored.vehicle_brand = SafeJsonStr(doc, "vehicleBrand");
        restored.vehicle_model = SafeJsonStr(doc, "vehicleModel");
        restored.vehicle_in_game_id = SafeJsonStr(doc, "vehicleInGameId");
        restored.fleet_number = SafeJsonStr(doc, "fleetNumber");

        restored.hardcore_eligible_at_start = SafeJsonBool(doc, "hardcoreEligibleAtStart", true);
        restored.has_forbidden_mods = SafeJsonBool(doc, "hasForbiddenMods", false);
        restored.forbidden_mods_summary = SafeJsonStr(doc, "forbiddenModsSummary");
        if (doc.contains("hardcoreSettings") && doc["hardcoreSettings"].is_object()) {
            const auto& hc = doc["hardcoreSettings"];
            restored.hc_traffic_ok = SafeJsonBool(hc, "trafficOk", false);
            restored.hc_fatigue_ok = SafeJsonBool(hc, "fatigueOk", false);
            restored.hc_police_ok = SafeJsonBool(hc, "policeOk", false);
            restored.hc_parking_ok = SafeJsonBool(hc, "parkingOk", false);
            restored.hc_road_events_ok = SafeJsonBool(hc, "roadEventsOk", false);
            restored.hc_rain_prob_ok = SafeJsonBool(hc, "rainProbOk", false);
            restored.hc_advanced_coupling_ok = SafeJsonBool(hc, "advancedCouplingOk", false);
            restored.hc_fuel_simulation_ok = SafeJsonBool(hc, "fuelSimOk", false);
            restored.hc_air_brake_ok = SafeJsonBool(hc, "airBrakeOk", false);
        }

        restored.token_sha256 = expected_token_sha;
        restored.started_at_sec = SafeJsonNum<int64_t>(chain_obj, "startedAtSec", CurrentUnixSeconds());
        restored.start_mono_ms = SafeJsonNum<int64_t>(chain_obj, "startMonoMs", 0);
        restored.accumulated_mono_ms = SafeJsonNum<int64_t>(chain_obj, "accumulatedMonoMs", 0);
        restored.session_mono_origin_ms = GetTickCount64();
        restored.genesis_hash = SafeJsonStr(chain_obj, "genesisHash");
        restored.last_hash = SafeJsonStr(chain_obj, "lastHash", restored.genesis_hash);

        if (chain_obj.contains("segments") && chain_obj["segments"].is_array()) {
            for (const auto& seg_j : chain_obj["segments"]) {
                if (!seg_j.is_object()) continue;
                ChainSegment seg{};
                seg.seq = SafeJsonNum<int32_t>(seg_j, "seq", 0);
                seg.mono_delta_ms = SafeJsonNum<int64_t>(seg_j, "monoDeltaMs", 0);
                seg.driven_km_10 = SafeJsonNum<int64_t>(seg_j, "drivenKm10", 0);
                seg.fuel_l_10 = SafeJsonNum<int64_t>(seg_j, "fuelL10", 0);
                seg.max_spd = SafeJsonNum<int32_t>(seg_j, "maxSpd", 0);
                seg.dmg_veh = SafeJsonNum<int32_t>(seg_j, "dmgVeh", 0);
                seg.dmg_trl = SafeJsonNum<int32_t>(seg_j, "dmgTrl", 0);
                seg.dmg_crg = SafeJsonNum<int32_t>(seg_j, "dmgCrg", 0);
                seg.fines_count = SafeJsonNum<int32_t>(seg_j, "finesCount", 0);
                seg.hc_disq = SafeJsonNum<int32_t>(seg_j, "hcDisq", 0);
                seg.hash = SafeJsonStr(seg_j, "hash");
                restored.segments.push_back(std::move(seg));
            }
        }

        if (chain_obj.contains("highWater") && chain_obj["highWater"].is_object()) {
            const auto& hw = chain_obj["highWater"];
            restored.last_mono_delta_ms = SafeJsonNum<int64_t>(hw, "monoDeltaMs", 0);
            restored.last_driven_km_10 = SafeJsonNum<int64_t>(hw, "drivenKm10", 0);
            restored.last_fuel_l_10 = SafeJsonNum<int64_t>(hw, "fuelL10", 0);
            restored.last_max_spd = SafeJsonNum<int32_t>(hw, "maxSpd", 0);
            restored.last_dmg_veh = SafeJsonNum<int32_t>(hw, "dmgVeh", 0);
            restored.last_dmg_trl = SafeJsonNum<int32_t>(hw, "dmgTrl", 0);
            restored.last_dmg_crg = SafeJsonNum<int32_t>(hw, "dmgCrg", 0);
            restored.last_fines_count = SafeJsonNum<int32_t>(hw, "finesCount", 0);
            restored.last_hc_disq = SafeJsonNum<int32_t>(hw, "hcDisq", 0);
        }

        if (restored.client_job_uuid.empty() || restored.genesis_hash.empty()) {
            return false;
        }

        active_ = std::move(restored);

        out_resume = LocalVaultResumeData{};
        out_resume.client_job_uuid = active_.client_job_uuid;
        out_resume.server_job_id = active_.server_job_id;
        out_resume.started_at_sec = active_.started_at_sec;
        out_resume.driven_distance_km = SafeJsonNum<double>(state_obj, "drivenDistanceKm", 0.0);
        out_resume.fuel_used_liters = SafeJsonNum<double>(state_obj, "fuelUsedLiters", 0.0);
        out_resume.max_speed_kmh = SafeJsonNum<float>(state_obj, "maxSpeedKmh", 0.0f);
        out_resume.average_speed_kmh = SafeJsonNum<float>(state_obj, "averageSpeedKmh", 0.0f);
        out_resume.accum_vehicle_damage = SafeJsonNum<float>(state_obj, "accumVehicleDamage", 0.0f);
        out_resume.accum_trailer_damage = SafeJsonNum<float>(state_obj, "accumTrailerDamage", 0.0f);
        out_resume.accum_cargo_damage = SafeJsonNum<float>(state_obj, "accumCargoDamage", 0.0f);
        out_resume.duration_seconds = SafeJsonNum<int64_t>(state_obj, "durationSeconds", 0);
        out_resume.hardcore_eligible_at_start = active_.hardcore_eligible_at_start;
        out_resume.hardcore_disqualified = SafeJsonBool(state_obj, "hardcoreDisqualified", false) || (active_.last_hc_disq != 0);
        out_resume.hardcore_disqualify_reason = SafeJsonStr(state_obj, "hardcoreDisqualifyReason");
        out_resume.speeding_seconds = SafeJsonNum<float>(state_obj, "speedingSeconds", 0.0f);
        out_resume.sustained_race_miles = SafeJsonBool(state_obj, "sustainedRaceMiles", false);
        out_resume.sustained_invalid_stats = SafeJsonBool(state_obj, "sustainedInvalidStats", false);
        out_resume.max_continuous_overspeed_sec = SafeJsonNum<float>(state_obj, "maxContinuousOverspeedSec", 0.0f);
        out_resume.max_continuous_invalid_sec = SafeJsonNum<float>(state_obj, "maxContinuousInvalidSec", 0.0f);
        out_resume.comfort_score = SafeJsonNum<float>(state_obj, "comfortScore", 100.0f);
        out_resume.max_lateral_g = SafeJsonNum<float>(state_obj, "maxLateralG", 0.0f);
        out_resume.max_braking_g = SafeJsonNum<float>(state_obj, "maxBrakingG", 0.0f);
        out_resume.harsh_braking_count = SafeJsonNum<int32_t>(state_obj, "harshBrakingCount", 0);
        out_resume.sharp_turn_count = SafeJsonNum<int32_t>(state_obj, "sharpTurnCount", 0);
        out_resume.hard_accel_count = SafeJsonNum<int32_t>(state_obj, "hardAccelCount", 0);
        out_resume.coach_current_stage = SafeJsonNum<uint32_t>(state_obj, "coachCurrentStage", 0);
        out_resume.coach_satisfaction = SafeJsonNum<float>(state_obj, "coachSatisfaction", 1.0f);
        out_resume.coach_min_satisfaction = SafeJsonNum<float>(state_obj, "coachMinSatisfaction", 1.0f);
        if (state_obj.contains("coachStops")) {
            out_resume.coach_stops = DeserializeCoachStops(state_obj["coachStops"]);
        }
        if (state_obj.contains("fines")) {
            out_resume.fines = DeserializeFines(state_obj["fines"]);
        }
        if (state_obj.contains("incidents")) {
            out_resume.incidents = DeserializeIncidents(state_obj["incidents"]);
        }
        if (state_obj.contains("routePath")) {
            out_resume.route_path = DeserializeRoutePoints(state_obj["routePath"]);
        }
        out_resume.resumed_from_cloud = active_.resumed_from_cloud;
        out_resume.draft_route_url = active_.draft_route_url;

        Logger::Instance().Info(
            "VAULT",
            "Resumed active job from local vault: uuid=" + active_.client_job_uuid +
                " | driven=" + std::to_string(static_cast<int>(out_resume.driven_distance_km)) +
                " km | segments=" + std::to_string(active_.segments.size()) +
                " | incidents=" + std::to_string(out_resume.incidents.size()));
        return true;
    } catch (...) {
        return false;
    }
}

std::string LocalJobVault::BeginJob(
    const TelemetrySnapshot& snap,
    const std::string& driver_token,
    const std::string& fleet_number,
    const std::string& game_mode) {
    std::lock_guard<std::mutex> lock(mutex_);

    const bool is_coach = (snap.job_category == "coach");
    const bool is_car = (snap.job_category == "car");
    ActiveState next{};
    next.active = true;
    next.client_job_uuid = security::GenerateUuidV4();
    next.server_job_id = snap.active_job_db_id;
    next.game_id = NormalizeGameIdStr(snap.game_id);
    next.game_mode = game_mode.empty() ? "sp" : game_mode;
    next.market_type = NormalizeMarketTypeForVault(snap.job_market, is_coach, is_car);
    next.job_category = is_coach ? "coach" : (is_car ? "car" : "truck");
    next.coach_route_fingerprint = snap.coach_route_fingerprint;
    next.source_city = snap.origin_city;
    next.destination_city = snap.destination_city;
    next.source_company = snap.origin_company;
    next.destination_company = snap.destination_company;
    next.cargo_id = is_coach ? "Passengers" : snap.cargo_id;
    next.cargo_name = is_coach ? "Passengers" : snap.cargo_name;
    next.cargo_mass_tons = (is_coach || is_car) ? 0.0f : (snap.cargo_mass_kg / 1000.0f);
    next.planned_distance_km = snap.planned_distance_km;
    next.vehicle_brand = snap.truck_brand;
    next.vehicle_model = snap.truck_name;
    next.vehicle_in_game_id = snap.truck_in_game_id;
    next.fleet_number = fleet_number;

    next.hardcore_eligible_at_start = snap.hardcore_eligible_at_start;
    next.has_forbidden_mods = snap.hc_forbidden_mods_found;
    next.forbidden_mods_summary = snap.hc_forbidden_mods_list;
    next.hc_traffic_ok = snap.hc_traffic_ok;
    next.hc_fatigue_ok = snap.hc_fatigue_ok;
    next.hc_police_ok = snap.hc_police_ok;
    next.hc_parking_ok = snap.hc_parking_ok;
    next.hc_road_events_ok = snap.hc_road_events_ok;
    next.hc_rain_prob_ok = snap.hc_rain_prob_ok;
    next.hc_advanced_coupling_ok = snap.hc_advanced_coupling_ok;
    next.hc_fuel_simulation_ok = snap.hc_fuel_simulation_ok;
    next.hc_air_brake_ok = snap.hc_air_brake_ok;

    next.token_sha256 = security::ComputeSha256Hex(driver_token);
    next.started_at_sec = snap.job_start_timestamp_sec > 0 ? snap.job_start_timestamp_sec : CurrentUnixSeconds();
    next.session_mono_origin_ms = GetTickCount64();
    next.start_mono_ms = static_cast<int64_t>(next.session_mono_origin_ms);
    next.accumulated_mono_ms = 0;

    // Genesis hash: chain:v1:start|uuid|tokenSha256|gameId|sourceCity|destinationCity|cargoId|startedAtSec|startMonoMs
    const std::string genesis_msg =
        "chain:v1:start|" + next.client_job_uuid + "|" + next.token_sha256 + "|" +
        next.game_id + "|" + next.source_city + "|" + next.destination_city + "|" +
        next.cargo_id + "|" + std::to_string(next.started_at_sec) + "|" +
        std::to_string(next.start_mono_ms);
    next.genesis_hash = security::ComputeClientHmacHex(genesis_msg);
    next.last_hash = next.genesis_hash;

    active_ = std::move(next);
    if (!driver_token.empty()) {
        PersistActiveStateLocked(snap, driver_token);
    }

    Logger::Instance().Info(
        "VAULT",
        "Created local job vault: uuid=" + active_.client_job_uuid +
            " | route=" + active_.source_city + " -> " + active_.destination_city);
    return active_.client_job_uuid;
}

bool LocalJobVault::BeginJobFromCloudResume(
    const TelemetrySnapshot& snap,
    const CloudOngoingJobResume& cloud,
    const std::string& driver_token,
    const std::string& fleet_number,
    const std::string& game_mode,
    LocalVaultResumeData& out_resume) {
    if (!cloud.valid || cloud.job_id.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);

    const bool is_coach = (snap.job_category == "coach" || cloud.job_category == "coach");
    const bool is_car = (snap.job_category == "car" || cloud.job_category == "car");

    ActiveState next{};
    next.active = true;
    next.client_job_uuid = (!cloud.client_job_uuid.empty() && cloud.client_job_uuid.size() >= 8)
                               ? cloud.client_job_uuid
                               : security::GenerateUuidV4();
    next.server_job_id = cloud.job_id;
    next.resumed_from_cloud = true;
    next.draft_route_url = cloud.draft_route_url;
    next.game_id = NormalizeGameIdStr(snap.game_id.empty() ? cloud.game_id : snap.game_id);
    next.game_mode = game_mode.empty() ? "sp" : game_mode;
    next.market_type = NormalizeMarketTypeForVault(snap.job_market, is_coach, is_car);
    next.job_category = is_coach ? "coach" : (is_car ? "car" : "truck");
    next.coach_route_fingerprint = snap.coach_route_fingerprint;
    next.source_city = snap.origin_city.empty() ? cloud.source_city : snap.origin_city;
    next.destination_city = snap.destination_city.empty() ? cloud.destination_city : snap.destination_city;
    next.source_company = snap.origin_company;
    next.destination_company = snap.destination_company;
    next.cargo_id = is_coach ? "Passengers" : (snap.cargo_id.empty() ? cloud.cargo_id : snap.cargo_id);
    next.cargo_name = is_coach ? "Passengers" : (snap.cargo_name.empty() ? cloud.cargo_name : snap.cargo_name);
    next.cargo_mass_tons = (is_coach || is_car) ? 0.0f : (snap.cargo_mass_kg / 1000.0f);
    next.planned_distance_km = snap.planned_distance_km > 0 ? snap.planned_distance_km : cloud.planned_distance_km;
    next.vehicle_brand = snap.truck_brand;
    next.vehicle_model = snap.truck_name;
    next.vehicle_in_game_id = snap.truck_in_game_id;
    next.fleet_number = fleet_number;

    next.hardcore_eligible_at_start = cloud.hardcore_eligible_at_start;
    next.has_forbidden_mods = snap.hc_forbidden_mods_found;
    next.forbidden_mods_summary = snap.hc_forbidden_mods_list;
    next.hc_traffic_ok = snap.hc_traffic_ok;
    next.hc_fatigue_ok = snap.hc_fatigue_ok;
    next.hc_police_ok = snap.hc_police_ok;
    next.hc_parking_ok = snap.hc_parking_ok;
    next.hc_road_events_ok = snap.hc_road_events_ok;
    next.hc_rain_prob_ok = snap.hc_rain_prob_ok;
    next.hc_advanced_coupling_ok = snap.hc_advanced_coupling_ok;
    next.hc_fuel_simulation_ok = snap.hc_fuel_simulation_ok;
    next.hc_air_brake_ok = snap.hc_air_brake_ok;

    next.token_sha256 = security::ComputeSha256Hex(driver_token);
    next.started_at_sec = (cloud.started_at_sec >= 1700000000) ? cloud.started_at_sec : CurrentUnixSeconds();
    next.session_mono_origin_ms = GetTickCount64();
    next.start_mono_ms = static_cast<int64_t>(next.session_mono_origin_ms);
    next.accumulated_mono_ms = std::max<int64_t>(0, cloud.duration_seconds) * 1000;

    // Genesis hash bound to cloud's clientJobUuid & startedAtSec
    const std::string genesis_msg =
        "chain:v1:start|" + next.client_job_uuid + "|" + next.token_sha256 + "|" +
        next.game_id + "|" + next.source_city + "|" + next.destination_city + "|" +
        next.cargo_id + "|" + std::to_string(next.started_at_sec) + "|" +
        std::to_string(next.start_mono_ms);
    next.genesis_hash = security::ComputeClientHmacHex(genesis_msg);
    next.last_hash = next.genesis_hash;

    // Seed Session-1 baseline metrics as segment #1 so Hash Chain is monotonically locked from Session 1
    const int64_t base_mono_ms = next.accumulated_mono_ms;
    const int64_t base_km_10 = static_cast<int64_t>(std::llround(std::max(0.0, cloud.driven_distance_km) * 10.0));
    const int64_t base_fuel_10 = static_cast<int64_t>(std::llround(std::max(0.0, cloud.fuel_used_liters) * 10.0));
    const int32_t base_max_spd = static_cast<int32_t>(std::lround(std::max(0.0f, cloud.max_speed_kmh)));
    const int32_t base_dmg_veh = std::clamp<int32_t>(static_cast<int32_t>(std::lround(cloud.accum_vehicle_damage * 100.0f)), 0, 1000);
    const int32_t base_dmg_trl = std::clamp<int32_t>(static_cast<int32_t>(std::lround(cloud.accum_trailer_damage * 100.0f)), 0, 1000);
    const int32_t base_dmg_crg = std::clamp<int32_t>(static_cast<int32_t>(std::lround(cloud.accum_cargo_damage * 100.0f)), 0, 100);
    const int32_t base_fines = static_cast<int32_t>(cloud.fines.size());
    const int32_t base_hc_disq = (cloud.hardcore_disqualified || !cloud.hardcore_eligible_at_start || snap.hardcore_disqualified) ? 1 : 0;

    const std::string seg1_msg =
        "chain:v1:cp|" + next.last_hash + "|1|" +
        std::to_string(base_mono_ms) + "|" + std::to_string(base_km_10) + "|" +
        std::to_string(base_fuel_10) + "|" + std::to_string(base_max_spd) + "|" +
        std::to_string(base_dmg_veh) + "|" + std::to_string(base_dmg_trl) + "|" +
        std::to_string(base_dmg_crg) + "|" + std::to_string(base_fines) + "|" +
        std::to_string(base_hc_disq);
    ChainSegment seg1{};
    seg1.seq = 1;
    seg1.mono_delta_ms = base_mono_ms;
    seg1.driven_km_10 = base_km_10;
    seg1.fuel_l_10 = base_fuel_10;
    seg1.max_spd = base_max_spd;
    seg1.dmg_veh = base_dmg_veh;
    seg1.dmg_trl = base_dmg_trl;
    seg1.dmg_crg = base_dmg_crg;
    seg1.fines_count = base_fines;
    seg1.hc_disq = base_hc_disq;
    seg1.hash = security::ComputeClientHmacHex(seg1_msg);

    next.last_hash = seg1.hash;
    next.last_mono_delta_ms = base_mono_ms;
    next.last_driven_km_10 = base_km_10;
    next.last_fuel_l_10 = base_fuel_10;
    next.last_max_spd = base_max_spd;
    next.last_dmg_veh = base_dmg_veh;
    next.last_dmg_trl = base_dmg_trl;
    next.last_dmg_crg = base_dmg_crg;
    next.last_fines_count = base_fines;
    next.last_hc_disq = base_hc_disq;
    next.segments.push_back(std::move(seg1));

    active_ = std::move(next);

    // Populate out_resume for TelemetrySnapshot hydration
    out_resume = LocalVaultResumeData{};
    out_resume.client_job_uuid = active_.client_job_uuid;
    out_resume.server_job_id = active_.server_job_id;
    out_resume.started_at_sec = active_.started_at_sec;
    out_resume.driven_distance_km = cloud.driven_distance_km;
    out_resume.fuel_used_liters = cloud.fuel_used_liters;
    out_resume.max_speed_kmh = cloud.max_speed_kmh;
    out_resume.average_speed_kmh = cloud.average_speed_kmh;
    out_resume.accum_vehicle_damage = cloud.accum_vehicle_damage;
    out_resume.accum_trailer_damage = cloud.accum_trailer_damage;
    out_resume.accum_cargo_damage = cloud.accum_cargo_damage;
    out_resume.duration_seconds = cloud.duration_seconds;
    out_resume.hardcore_eligible_at_start = cloud.hardcore_eligible_at_start;
    out_resume.hardcore_disqualified = (base_hc_disq != 0);
    out_resume.hardcore_disqualify_reason = !cloud.hardcore_disqualify_reason.empty()
                                                ? cloud.hardcore_disqualify_reason
                                                : snap.hardcore_disqualify_reason;
    out_resume.sustained_race_miles = cloud.sustained_race_miles;
    out_resume.sustained_invalid_stats = cloud.sustained_invalid_stats;
    out_resume.max_continuous_overspeed_sec = cloud.max_continuous_overspeed_sec;
    out_resume.max_continuous_invalid_sec = cloud.max_continuous_invalid_sec;
    out_resume.comfort_score = cloud.comfort_score;
    out_resume.max_lateral_g = cloud.max_lateral_g;
    out_resume.max_braking_g = cloud.max_braking_g;
    out_resume.harsh_braking_count = cloud.harsh_braking_count;
    out_resume.sharp_turn_count = cloud.sharp_turn_count;
    out_resume.hard_accel_count = cloud.hard_accel_count;
    out_resume.coach_current_stage = cloud.coach_current_stage;
    out_resume.coach_satisfaction = cloud.coach_satisfaction;
    out_resume.coach_min_satisfaction = cloud.coach_min_satisfaction;
    out_resume.coach_stops = cloud.coach_stops;
    out_resume.fines = cloud.fines;
    out_resume.incidents = cloud.incidents;
    out_resume.resumed_from_cloud = true;
    out_resume.draft_route_url = cloud.draft_route_url;
    out_resume.locked_cargo_price = cloud.locked_cargo_price;
    out_resume.is_special_contract = cloud.is_special_contract;

    // Persist hydrated local vault immediately using Session-1 baseline state
    if (!driver_token.empty()) {
        TelemetrySnapshot hydrated_snap = snap;
        hydrated_snap.job_driven_distance_km = static_cast<float>(cloud.driven_distance_km);
        hydrated_snap.job_fuel_consumed_liters = static_cast<float>(cloud.fuel_used_liters);
        hydrated_snap.job_max_speed_kmh = cloud.max_speed_kmh;
        hydrated_snap.job_average_speed_kmh = cloud.average_speed_kmh;
        hydrated_snap.job_accum_vehicle_damage = cloud.accum_vehicle_damage;
        hydrated_snap.job_accum_trailer_damage = cloud.accum_trailer_damage;
        hydrated_snap.job_accum_cargo_damage = cloud.accum_cargo_damage;
        hydrated_snap.hardcore_disqualified = out_resume.hardcore_disqualified;
        hydrated_snap.hardcore_disqualify_reason = out_resume.hardcore_disqualify_reason;
        hydrated_snap.sustained_race_miles = cloud.sustained_race_miles;
        hydrated_snap.sustained_invalid_stats = cloud.sustained_invalid_stats;
        hydrated_snap.max_continuous_overspeed_sec = cloud.max_continuous_overspeed_sec;
        hydrated_snap.max_continuous_invalid_sec = cloud.max_continuous_invalid_sec;
        hydrated_snap.comfort_score = cloud.comfort_score;
        hydrated_snap.max_lateral_g = cloud.max_lateral_g;
        hydrated_snap.max_braking_g = cloud.max_braking_g;
        hydrated_snap.harsh_braking_count = cloud.harsh_braking_count;
        hydrated_snap.sharp_turn_count = cloud.sharp_turn_count;
        hydrated_snap.hard_accel_count = cloud.hard_accel_count;
        hydrated_snap.job_fines = cloud.fines;
        hydrated_snap.job_incidents = cloud.incidents;
        if (!cloud.coach_stops.empty()) hydrated_snap.coach_stops = cloud.coach_stops;
        hydrated_snap.coach_current_stage = cloud.coach_current_stage;
        hydrated_snap.coach_satisfaction = cloud.coach_satisfaction;
        hydrated_snap.coach_min_satisfaction = cloud.coach_min_satisfaction;
        PersistActiveStateLocked(hydrated_snap, driver_token);
    }

    if (!cloud.draft_route_url.empty()) {
        WriteHydrateDraftRouteRequest(cloud.job_id, cloud.draft_route_url);
    }

    Logger::Instance().Info(
        "VAULT",
        "Hydrated local vault from Cloud Resume: jobId=#" + active_.server_job_id +
            " | uuid=" + active_.client_job_uuid +
            " | driven=" + std::to_string(static_cast<int>(cloud.driven_distance_km)) +
            " km | incidents=" + std::to_string(cloud.incidents.size()) +
            " | draftRoute=" + (cloud.draft_route_url.empty() ? "none" : "yes"));
    return true;
}

void LocalJobVault::MarkCloudResumedDraftUrl(
    const std::string& server_job_id,
    const std::string& draft_route_url,
    const std::string& driver_token) {
    if (server_job_id.empty()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active_.active) return;
        active_.server_job_id = server_job_id;
        active_.resumed_from_cloud = true;
        if (!draft_route_url.empty()) {
            active_.draft_route_url = draft_route_url;
        }
        if (!driver_token.empty()) {
            const auto snap = TelemetryState::Instance().GetSnapshot();
            PersistActiveStateLocked(snap, driver_token);
        }
    }
    if (!draft_route_url.empty()) {
        WriteHydrateDraftRouteRequest(server_job_id, draft_route_url);
    }
}

bool LocalJobVault::WriteHydrateDraftRouteRequest(
    const std::string& server_job_id,
    const std::string& draft_route_url) {
    if (server_job_id.empty() || draft_route_url.empty()) return false;
    try {
        const auto comp_data = ConfigManager::Instance().GetCompanionDataDirectory();
        if (comp_data.empty()) return false;
        const auto snap_dir = comp_data / L"pending_snapshots";
        const json req_doc = {
            {"jobId", server_job_id},
            {"draftRouteUrl", draft_route_url},
        };
        const auto target = snap_dir / ("hydrate_" + server_job_id + ".req");
        return AtomicWriteSealedFile(
            target,
            req_doc.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    } catch (...) {
        return false;
    }
}

bool LocalJobVault::WriteCloudSnapshotHandoff(
    const TelemetrySnapshot& snap,
    const std::string& game_mode) const {
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active_.active) return false;
        const std::string job_id = !active_.server_job_id.empty()
                                       ? active_.server_job_id
                                       : snap.active_job_db_id;
        if (job_id.empty()) return false;

        const auto comp_data = ConfigManager::Instance().GetCompanionDataDirectory();
        if (comp_data.empty()) return false;
        const auto snap_dir = comp_data / L"pending_snapshots";

        const int64_t mono_ms = ComputeCurrentMonoDeltaMsLocked();
        const int64_t duration_sec = std::max<int64_t>(1, mono_ms / 1000);
        const bool is_coach = (active_.job_category == "coach");

        json snapshot_meta = {
            {"clientJobUuid", active_.client_job_uuid},
            {"pluginVersion", NISMARA_VERSION},
            {"gameId", active_.game_id},
            {"gameMode", game_mode.empty() ? active_.game_mode : game_mode},
            {"jobCategory", active_.job_category},
            {"currentStage", snap.coach_current_stage},
            {"averageSpeedKmh", std::round(snap.job_average_speed_kmh * 10.0) / 10.0},
            {"drivenDistanceKm", std::round(std::max(0.0f, snap.job_driven_distance_km) * 10.0) / 10.0},
            {"fuelUsedLiters", std::round(std::max(0.0f, snap.job_fuel_consumed_liters) * 10.0) / 10.0},
            {"maxSpeedKmh", std::round(std::max(0.0f, snap.job_max_speed_kmh))},
            {"accumVehicleDamage", std::clamp(snap.job_accum_vehicle_damage, 0.0f, 10.0f)},
            {"accumTrailerDamage", std::clamp(snap.job_accum_trailer_damage, 0.0f, 10.0f)},
            {"accumCargoDamage", std::clamp(snap.job_accum_cargo_damage, 0.0f, 1.0f)},
            {"durationSeconds", duration_sec},
            {"lastPosX", snap.pos_x},
            {"lastPosY", snap.pos_y},
            {"lastPosZ", snap.pos_z},
            {"hardcoreDisqualified", snap.hardcore_disqualified || (active_.last_hc_disq != 0)},
            {"hardcoreDisqualifyReason", snap.hardcore_disqualify_reason},
            {"startedAtSec", active_.started_at_sec},
            {"speedCompliance", {
                {"sustainedRaceMiles", snap.sustained_race_miles},
                {"sustainedInvalidStats", snap.sustained_invalid_stats},
                {"maxRaceStreakSec", snap.max_continuous_overspeed_sec},
                {"maxInvalidStreakSec", snap.max_continuous_invalid_sec},
            }},
            {"comfort", {
                {"comfortScore", std::round(snap.comfort_score * 10.0) / 10.0},
                {"score", std::round(snap.comfort_score * 10.0) / 10.0},
                {"maxLateralG", std::round(snap.max_lateral_g * 100.0) / 100.0},
                {"maxBrakingG", std::round(snap.max_braking_g * 100.0) / 100.0},
                {"harshBrakingCount", snap.harsh_braking_count},
                {"sharpTurnCount", snap.sharp_turn_count},
                {"hardAccelCount", snap.hard_accel_count},
            }},
            {"fines", SerializeFines(snap.job_fines)},
            {"incidents", SerializeIncidents(snap.job_incidents)},
        };
        if (is_coach) {
            snapshot_meta["stops"] = SerializeCoachStops(snap.coach_stops);
            snapshot_meta["passengerSatisfaction"] = std::round(snap.coach_satisfaction * 1000.0) / 10.0;
            snapshot_meta["minPassengerSatisfaction"] = std::round(snap.coach_min_satisfaction * 1000.0) / 10.0;
        }

        json handoff = {
            {"jobId", job_id},
            {"gameId", active_.game_id},
            {"snapshot", std::move(snapshot_meta)},
            {"points", SerializeRoutePoints(snap.job_route_points)},
        };
        if (!active_.draft_route_url.empty()) {
            handoff["draftRouteUrl"] = active_.draft_route_url;
        }

        const auto target = snap_dir / (job_id + ".nsmsnap");
        return AtomicWriteSealedFile(
            target,
            handoff.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    } catch (...) {
        return false;
    }
}

void LocalJobVault::UpdateServerJobId(const std::string& server_job_id, const std::string& driver_token) {
    if (server_job_id.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.active || active_.server_job_id == server_job_id) return;
    active_.server_job_id = server_job_id;
    const auto snap = TelemetryState::Instance().GetSnapshot();
    if (!driver_token.empty()) {
        PersistActiveStateLocked(snap, driver_token);
    }
}

void LocalJobVault::UpdateActiveVehicle(
    const std::string& brand,
    const std::string& model,
    const std::string& in_game_id,
    const std::string& fleet_number,
    const std::string& driver_token) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.active) return;

    const bool changed =
        (active_.vehicle_brand != brand) ||
        (active_.vehicle_model != model) ||
        (active_.vehicle_in_game_id != in_game_id) ||
        (active_.fleet_number != fleet_number);
    if (!changed) return;

    active_.vehicle_brand = brand;
    active_.vehicle_model = model;
    active_.vehicle_in_game_id = in_game_id;
    active_.fleet_number = fleet_number;

    const auto snap = TelemetryState::Instance().GetSnapshot();
    if (!driver_token.empty()) {
        PersistActiveStateLocked(snap, driver_token);
    }

    Logger::Instance().Info(
        "VAULT",
        "Updated active job vehicle: " +
            (brand.empty() ? std::string("(no-brand)") : brand) + " " + model +
            " (" + in_game_id + ", fleet=" + (fleet_number.empty() ? std::string("SEWA") : fleet_number) + ")");
}

bool LocalJobVault::AppendCheckpoint(
    const TelemetrySnapshot& snap,
    const std::string& driver_token,
    const std::string& fleet_number,
    const std::string& game_mode) {
    if (driver_token.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.active) return false;

    if (!fleet_number.empty()) active_.fleet_number = fleet_number;
    if (!game_mode.empty()) active_.game_mode = game_mode;
    if (!snap.active_job_db_id.empty()) active_.server_job_id = snap.active_job_db_id;

    const int64_t mono_delta_ms = ComputeCurrentMonoDeltaMsLocked();
    const int64_t km_10 = std::max<int64_t>(
        active_.last_driven_km_10,
        static_cast<int64_t>(std::llround(std::max(0.0f, snap.job_driven_distance_km) * 10.0)));
    const int64_t fuel_10 = std::max<int64_t>(
        active_.last_fuel_l_10,
        static_cast<int64_t>(std::llround(std::max(0.0f, snap.job_fuel_consumed_liters) * 10.0)));
    const int32_t max_spd = std::max<int32_t>(
        active_.last_max_spd,
        static_cast<int32_t>(std::lround(std::max(0.0f, snap.job_max_speed_kmh))));
    const int32_t dmg_veh = std::max<int32_t>(
        active_.last_dmg_veh,
        std::clamp<int32_t>(static_cast<int32_t>(std::lround(snap.job_accum_vehicle_damage * 100.0f)), 0, 1000));
    const int32_t dmg_trl = std::max<int32_t>(
        active_.last_dmg_trl,
        std::clamp<int32_t>(static_cast<int32_t>(std::lround(snap.job_accum_trailer_damage * 100.0f)), 0, 1000));
    const int32_t dmg_crg = std::max<int32_t>(
        active_.last_dmg_crg,
        std::clamp<int32_t>(static_cast<int32_t>(std::lround(snap.job_accum_cargo_damage * 100.0f)), 0, 100));
    const int32_t fines_cnt = std::max<int32_t>(
        active_.last_fines_count,
        static_cast<int32_t>(snap.job_fines.size()));
    const int32_t hc_disq = (active_.last_hc_disq != 0 || snap.hardcore_disqualified) ? 1 : 0;

    const int32_t seq = static_cast<int32_t>(active_.segments.size()) + 1;
    const std::string cp_msg =
        "chain:v1:cp|" + active_.last_hash + "|" + std::to_string(seq) + "|" +
        std::to_string(mono_delta_ms) + "|" + std::to_string(km_10) + "|" +
        std::to_string(fuel_10) + "|" + std::to_string(max_spd) + "|" +
        std::to_string(dmg_veh) + "|" + std::to_string(dmg_trl) + "|" +
        std::to_string(dmg_crg) + "|" + std::to_string(fines_cnt) + "|" +
        std::to_string(hc_disq);

    ChainSegment seg{};
    seg.seq = seq;
    seg.mono_delta_ms = mono_delta_ms;
    seg.driven_km_10 = km_10;
    seg.fuel_l_10 = fuel_10;
    seg.max_spd = max_spd;
    seg.dmg_veh = dmg_veh;
    seg.dmg_trl = dmg_trl;
    seg.dmg_crg = dmg_crg;
    seg.fines_count = fines_cnt;
    seg.hc_disq = hc_disq;
    seg.hash = security::ComputeClientHmacHex(cp_msg);

    active_.last_hash = seg.hash;
    active_.last_mono_delta_ms = mono_delta_ms;
    active_.last_driven_km_10 = km_10;
    active_.last_fuel_l_10 = fuel_10;
    active_.last_max_spd = max_spd;
    active_.last_dmg_veh = dmg_veh;
    active_.last_dmg_trl = dmg_trl;
    active_.last_dmg_crg = dmg_crg;
    active_.last_fines_count = fines_cnt;
    active_.last_hc_disq = hc_disq;
    active_.segments.push_back(std::move(seg));

    return PersistActiveStateLocked(snap, driver_token);
}

bool LocalJobVault::FinalizeToOutbox(
    const TelemetrySnapshot& snap,
    const std::string& driver_token,
    const std::string& fleet_number,
    const std::string& game_mode,
    const std::string& end_event,
    bool is_late,
    uint64_t in_game_revenue,
    bool auto_park_used,
    std::string& out_client_job_uuid) {
    out_client_job_uuid.clear();
    if (driver_token.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_.active) return false;

    if (!fleet_number.empty()) active_.fleet_number = fleet_number;
    if (!game_mode.empty()) active_.game_mode = game_mode;
    if (!snap.active_job_db_id.empty()) active_.server_job_id = snap.active_job_db_id;

    const int64_t ended_at_sec = std::max(active_.started_at_sec, CurrentUnixSeconds());
    const int64_t total_mono_ms = ComputeCurrentMonoDeltaMsLocked();

    const int64_t final_km_10 = std::max<int64_t>(
        active_.last_driven_km_10,
        static_cast<int64_t>(std::llround(std::max(0.0f, snap.job_driven_distance_km) * 10.0)));
    const int64_t final_fuel_10 = std::max<int64_t>(
        active_.last_fuel_l_10,
        static_cast<int64_t>(std::llround(std::max(0.0f, snap.job_fuel_consumed_liters) * 10.0)));
    const int32_t final_max_spd = std::max<int32_t>(
        active_.last_max_spd,
        static_cast<int32_t>(std::lround(std::max(0.0f, snap.job_max_speed_kmh))));
    const int32_t final_dmg_veh = std::max<int32_t>(
        active_.last_dmg_veh,
        std::clamp<int32_t>(static_cast<int32_t>(std::lround(snap.job_accum_vehicle_damage * 100.0f)), 0, 1000));
    const int32_t final_dmg_trl = std::max<int32_t>(
        active_.last_dmg_trl,
        std::clamp<int32_t>(static_cast<int32_t>(std::lround(snap.job_accum_trailer_damage * 100.0f)), 0, 1000));
    const int32_t final_dmg_crg = std::max<int32_t>(
        active_.last_dmg_crg,
        std::clamp<int32_t>(static_cast<int32_t>(std::lround(snap.job_accum_cargo_damage * 100.0f)), 0, 100));
    const int32_t final_fines_cnt = std::max<int32_t>(
        active_.last_fines_count,
        static_cast<int32_t>(snap.job_fines.size()));
    const int32_t final_hc_disq = (active_.last_hc_disq != 0 || snap.hardcore_disqualified) ? 1 : 0;

    const std::string end_msg =
        "chain:v1:end|" + active_.last_hash + "|" + end_event + "|" +
        std::to_string(ended_at_sec) + "|" + std::to_string(total_mono_ms) + "|" +
        std::to_string(final_km_10) + "|" + std::to_string(final_fuel_10) + "|" +
        std::to_string(final_max_spd) + "|" + std::to_string(final_dmg_veh) + "|" +
        std::to_string(final_dmg_trl) + "|" + std::to_string(final_dmg_crg) + "|" +
        std::to_string(final_fines_cnt) + "|" + std::to_string(final_hc_disq);
    const std::string terminal_hash = security::ComputeClientHmacHex(end_msg);

    try {
        json segs = json::array();
        for (const auto& s : active_.segments) {
            segs.push_back({
                {"seq", s.seq},
                {"monoDeltaMs", s.mono_delta_ms},
                {"drivenKm10", s.driven_km_10},
                {"fuelL10", s.fuel_l_10},
                {"maxSpd", s.max_spd},
                {"dmgVeh", s.dmg_veh},
                {"dmgTrl", s.dmg_trl},
                {"dmgCrg", s.dmg_crg},
                {"finesCount", s.fines_count},
                {"hcDisq", s.hc_disq},
                {"hash", s.hash},
            });
        }

        const bool is_coach = (active_.job_category == "coach");
        const int64_t duration_sec = std::max<int64_t>(1, total_mono_ms / 1000);

        json payload = {
            {"clientJobUuid", active_.client_job_uuid},
            {"pluginVersion", NISMARA_VERSION},
            {"jobId", active_.server_job_id},
            {"resumedFromCloud", active_.resumed_from_cloud},
            {"draftRouteUrl", active_.draft_route_url},
            {"endEvent", end_event},
            {"startedAtSec", active_.started_at_sec},
            {"endedAtSec", ended_at_sec},
            {"gameId", active_.game_id},
            {"gameMode", active_.game_mode},
            {"marketType", active_.market_type},
            {"jobCategory", active_.job_category},
            {"coachRouteFingerprint", active_.coach_route_fingerprint},
            {"sourceCity", active_.source_city},
            {"destinationCity", active_.destination_city},
            {"sourceCompany", active_.source_company},
            {"destinationCompany", active_.destination_company},
            {"cargoId", active_.cargo_id},
            {"cargoName", active_.cargo_name},
            {"cargoMassTons", active_.cargo_mass_tons},
            {"plannedDistanceKm", active_.planned_distance_km},
            {"vehicleBrand", active_.vehicle_brand},
            {"vehicleModel", active_.vehicle_model},
            {"vehicleInGameId", active_.vehicle_in_game_id},
            {"fleetNumber", active_.fleet_number},
            {"distanceKm", static_cast<double>(final_km_10) / 10.0},
            {"durationSeconds", duration_sec},
            {"fuelUsedL", static_cast<double>(final_fuel_10) / 10.0},
            {"maxSpeedKmh", final_max_spd},
            {"averageSpeedKmh", std::round(snap.job_average_speed_kmh * 10.0) / 10.0},
            {"vehicleDamagePct", final_dmg_veh},
            {"trailerDamagePct", final_dmg_trl},
            {"cargoDamagePct", final_dmg_crg},
            {"inGameRevenue", in_game_revenue},
            {"isLate", is_late},
            {"autoParkUsed", auto_park_used},
            {"warpDetected", snap.hardcore_warp_detected},
            {"speedingSeconds", snap.hardcore_speeding_seconds},
            {"restOverdueMinutes", snap.hardcore_rest_overdue_minutes},
            {"hasForbiddenMods", active_.has_forbidden_mods || snap.hc_forbidden_mods_found},
            {"forbiddenModsSummary", snap.hc_forbidden_mods_list.empty() ? active_.forbidden_mods_summary : snap.hc_forbidden_mods_list},
            {"isHardcoreEligible", active_.hardcore_eligible_at_start && (final_hc_disq == 0)},
            {"isHardcoreEligibleAtStart", active_.hardcore_eligible_at_start},
            {"hardcoreDisqualifiedDuringTrip", final_hc_disq != 0},
            {"hardcoreMidTripReason", snap.hardcore_disqualify_reason},
            {"hardcoreSettings", {
                {"trafficOk", snap.hc_traffic_ok && active_.hc_traffic_ok},
                {"fatigueOk", snap.hc_fatigue_ok && active_.hc_fatigue_ok},
                {"policeOk", snap.hc_police_ok && active_.hc_police_ok},
                {"parkingOk", snap.hc_parking_ok && active_.hc_parking_ok},
                {"roadEventsOk", snap.hc_road_events_ok && active_.hc_road_events_ok},
                {"rainProbOk", snap.hc_rain_prob_ok && active_.hc_rain_prob_ok},
                {"advancedCouplingOk", snap.hc_advanced_coupling_ok && active_.hc_advanced_coupling_ok},
                {"fuelSimOk", snap.hc_fuel_simulation_ok && active_.hc_fuel_simulation_ok},
                {"airBrakeOk", snap.hc_air_brake_ok && active_.hc_air_brake_ok},
            }},
            {"speedCompliance", {
                {"sustainedRaceMiles", snap.sustained_race_miles},
                {"sustainedInvalidStats", snap.sustained_invalid_stats},
                {"maxRaceStreakSec", snap.max_continuous_overspeed_sec},
                {"maxInvalidStreakSec", snap.max_continuous_invalid_sec},
                {"graceWindowSec", snap.speed_grace_limit_sec},
                {"invalidGraceWindowSec", snap.invalid_grace_limit_sec},
            }},
            {"comfort", {
                {"comfortScore", std::round(snap.comfort_score * 10.0) / 10.0},
                {"score", std::round(snap.comfort_score * 10.0) / 10.0},
                {"maxLateralG", std::round(snap.max_lateral_g * 100.0) / 100.0},
                {"maxBrakingG", std::round(snap.max_braking_g * 100.0) / 100.0},
                {"harshBrakingCount", snap.harsh_braking_count},
                {"sharpTurnCount", snap.sharp_turn_count},
                {"hardAccelCount", snap.hard_accel_count},
            }},
            {"fines", SerializeFines(snap.job_fines)},
            {"incidents", SerializeIncidents(snap.job_incidents)},
            {"routePath", SerializeRoutePoints(snap.job_route_points)},
            {"journalProof", {
                {"version", 1},
                {"clientJobUuid", active_.client_job_uuid},
                {"gameId", active_.game_id},
                {"startedAtSec", active_.started_at_sec},
                {"startMonoMs", active_.start_mono_ms},
                {"endedAtSec", ended_at_sec},
                {"totalMonoMs", total_mono_ms},
                {"endEvent", end_event},
                {"genesisHash", active_.genesis_hash},
                {"terminalHash", terminal_hash},
                {"segments", segs},
            }},
        };

        if (is_coach) {
            payload["totalPassengers"] = snap.coach_total_passengers;
            payload["stops"] = SerializeCoachStops(snap.coach_stops);
            payload["passengerSatisfaction"] = std::round(snap.coach_satisfaction * 1000.0) / 10.0;
            payload["minPassengerSatisfaction"] = std::round(snap.coach_min_satisfaction * 1000.0) / 10.0;
        }

        std::string sealed;
        if (!security::SealJobVaultBlob(payload.dump(), driver_token, sealed)) {
            return false;
        }

        const auto pending_dir = ConfigManager::Instance().GetPendingJobsDirectory();
        if (pending_dir.empty()) return false;
        const auto outbox_path = pending_dir / (active_.client_job_uuid + ".nsmjob");

        // Write-Ahead: atomically persist to pending_jobs/<uuid>.nsmjob BEFORE removing active journal
        if (!AtomicWriteSealedFile(outbox_path, sealed)) {
            return false;
        }

        const auto active_path = GetActiveJobPath(active_.game_id);
        std::error_code ec;
        if (!active_path.empty()) {
            std::filesystem::remove(active_path, ec);
        }

        out_client_job_uuid = active_.client_job_uuid;
        Logger::Instance().Info(
            "VAULT",
            "Finalized job to outbox (" + end_event + "): uuid=" + out_client_job_uuid +
                " | km=" + std::to_string(static_cast<double>(final_km_10) / 10.0) +
                " | segments=" + std::to_string(active_.segments.size()));

        active_ = ActiveState{};
        return true;
    } catch (...) {
        return false;
    }
}

int32_t LocalJobVault::CountPendingOutbox() const {
    try {
        const auto dir = ConfigManager::Instance().GetPendingJobsDirectory();
        std::error_code ec;
        if (dir.empty() || !std::filesystem::exists(dir, ec)) return 0;
        int32_t count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == L".nsmjob") {
                ++count;
            }
        }
        return count;
    } catch (...) {
        return 0;
    }
}

std::vector<PendingOutboxEntry> LocalJobVault::LoadPendingOutbox(const std::string& driver_token) const {
    std::vector<PendingOutboxEntry> entries;
    if (driver_token.empty()) return entries;

    try {
        const auto dir = ConfigManager::Instance().GetPendingJobsDirectory();
        std::error_code ec;
        if (dir.empty() || !std::filesystem::exists(dir, ec)) return entries;

        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) || entry.path().extension() != L".nsmjob") {
                continue; // Ignores .tmp files automatically
            }

            std::string sealed;
            if (!ReadFileToString(entry.path(), sealed)) {
                continue;
            }
            std::string plaintext;
            if (!security::UnsealJobVaultBlob(sealed, driver_token, plaintext)) {
                continue;
            }

            try {
                const json parsed = json::parse(plaintext);
                PendingOutboxEntry item{};
                item.file_path = entry.path();
                item.client_job_uuid = SafeJsonStr(parsed, "clientJobUuid");
                item.ended_at_sec = SafeJsonNum<int64_t>(parsed, "endedAtSec", 0);
                item.json_payload = std::move(plaintext);
                entries.push_back(std::move(item));
            } catch (...) {
                continue;
            }
        }

        std::sort(entries.begin(), entries.end(), [](const PendingOutboxEntry& a, const PendingOutboxEntry& b) {
            return a.ended_at_sec < b.ended_at_sec;
        });
    } catch (...) {}

    return entries;
}

bool LocalJobVault::RemovePendingOutbox(const std::filesystem::path& file_path) const {
    try {
        std::error_code ec;
        return std::filesystem::remove(file_path, ec);
    } catch (...) {
        return false;
    }
}

bool LocalJobVault::QuarantinePendingOutbox(const std::filesystem::path& file_path) const {
    try {
        const auto qdir = ConfigManager::Instance().GetQuarantineJobsDirectory();
        std::error_code ec;
        if (qdir.empty()) {
            return std::filesystem::remove(file_path, ec);
        }
        std::filesystem::create_directories(qdir, ec);
        const auto dest = qdir / file_path.filename();
        return MoveFileExW(file_path.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    } catch (...) {
        return false;
    }
}

void LocalJobVault::ClearMemoryState() {
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = ActiveState{};
}

bool LocalJobVault::HasActiveJob() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_.active;
}

std::string LocalJobVault::GetActiveClientJobUuid() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return active_.client_job_uuid;
}

} // namespace nismara::core
