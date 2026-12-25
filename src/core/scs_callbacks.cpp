#include "scs/scs-telemetry.h"
#include "core/api_client.hpp"
#include "core/companion_gate.hpp"
#include "core/config_manager.hpp"
#include "core/profile_validator.hpp"
#include "core/server_detector.hpp"
#include "core/discord_rpc.hpp"
#include "core/local_job_vault.hpp"
#include "core/logger.hpp"
#include "core/radio_link.hpp"
#include "core/storing_link.hpp"
#include "core/telemetry_state.hpp"
#include "hooks/dx11_hook.hpp"
#include "hooks/controller_hotkey.hpp"
#include "ui/cabin_hud.hpp"
#include "ui/tablet_gui.hpp"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <thread>

namespace {

scs_log_t g_game_log = nullptr;
std::string g_last_logged_hc_summary;

void LogToGame(const scs_log_type_t type, const char* format, ...) {
    char buffer[1024] = {0};
    va_list args;
    va_start(args, format);
    vsnprintf_s(buffer, sizeof(buffer), _TRUNCATE, format, args);
    va_end(args);

    if (g_game_log) {
        g_game_log(type, buffer);
    }

    // Mirror all plugin messages into %LOCALAPPDATA%\Nismara Companion\logs\plugin_<game>.log
    try {
        std::string msg(buffer);
        constexpr const char* kPrefix = "[NismaraTracker] ";
        if (msg.rfind(kPrefix, 0) == 0) {
            msg.erase(0, std::strlen(kPrefix));
        }
        auto& logger = nismara::core::Logger::Instance();
        if (type == SCS_LOG_TYPE_error) {
            logger.Error("GAME", msg);
        } else if (type == SCS_LOG_TYPE_warning) {
            logger.Warn("GAME", msg);
        } else {
            logger.Info("GAME", msg);
        }
    } catch (...) {}
}

const scs_named_value_t* FindNamedAttr(
    const scs_named_value_t* attributes,
    const char* name,
    const scs_u32_t index,
    const scs_value_type_t expected_type) {
    if (!attributes) {
        return nullptr;
    }
    for (const scs_named_value_t* current = attributes; current->name != nullptr; ++current) {
        if (current->index == index && std::strcmp(current->name, name) == 0) {
            if (current->value.type == expected_type) {
                return current;
            }
            return nullptr;
        }
    }
    return nullptr;
}

const scs_named_value_t* FindAttribute(
    const scs_telemetry_configuration_t& config,
    const char* name,
    const scs_u32_t index,
    const scs_value_type_t expected_type) {
    return FindNamedAttr(config.attributes, name, index, expected_type);
}

std::string GetStringAttribute(
    const scs_telemetry_configuration_t& config,
    const char* name,
    const char* fallback = "") {
    const auto* attr = FindAttribute(config, name, SCS_U32_NIL, SCS_VALUE_TYPE_string);
    if (attr && attr->value.value_string.value) {
        return attr->value.value_string.value;
    }
    return fallback;
}

std::string GetIndexedStringAttribute(
    const scs_telemetry_configuration_t& config,
    const char* name,
    const scs_u32_t index,
    const char* fallback = "") {
    const auto* attr = FindAttribute(config, name, index, SCS_VALUE_TYPE_string);
    if (attr && attr->value.value_string.value) {
        return attr->value.value_string.value;
    }
    return fallback;
}

float GetFloatAttribute(
    const scs_telemetry_configuration_t& config,
    const char* name,
    float fallback = 0.0f) {
    const auto* attr = FindAttribute(config, name, SCS_U32_NIL, SCS_VALUE_TYPE_float);
    return attr ? attr->value.value_float.value : fallback;
}

uint32_t GetU32Attribute(
    const scs_telemetry_configuration_t& config,
    const char* name,
    uint32_t fallback = 0) {
    const auto* attr = FindAttribute(config, name, SCS_U32_NIL, SCS_VALUE_TYPE_u32);
    return attr ? attr->value.value_u32.value : fallback;
}

uint32_t GetIndexedU32Attribute(
    const scs_telemetry_configuration_t& config,
    const char* name,
    const scs_u32_t index,
    uint32_t fallback = 0) {
    const auto* attr = FindAttribute(config, name, index, SCS_VALUE_TYPE_u32);
    return attr ? attr->value.value_u32.value : fallback;
}

std::string FormatUtcTimestampNow() {
    std::time_t now_t = std::time(nullptr);
    std::tm utc_tm{};
    gmtime_s(&utc_tm, &now_t);
    char buf[32] = {0};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &utc_tm);
    return std::string(buf);
}

std::string FormatIsoUtcNow() {
    std::time_t now_t = std::time(nullptr);
    std::tm utc_tm{};
    gmtime_s(&utc_tm, &now_t);
    char buf[32] = {0};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc_tm);
    return std::string(buf);
}

// ============================================================================
// Collision Incident Debounce Aggregator (1.5s window)
// ============================================================================
struct PendingCollisionBucket {
    bool active{false};
    std::chrono::steady_clock::time_point last_hit_time{};
    float chassis_delta_pct{0.0f};
    float trailer_delta_pct{0.0f};
    float cargo_delta_pct{0.0f};
    int32_t x{0};
    int32_t z{0};
};

PendingCollisionBucket g_pending_collision{};
std::mutex g_collision_mutex;

// Short stationary spawn-settle grace window after job start, trailer couple, or world entry
// so SCS SDK initial pre-existing wear frames (e.g. External Contracts / owned truck & trailer)
// seed `job_prev_wear_*` cleanly without ever being logged as collision damage.
std::chrono::steady_clock::time_point g_wear_baseline_grace_until{};
std::mutex g_wear_grace_mutex;

void ArmWearBaselineGraceWindow(int seconds = 3) {
    std::lock_guard<std::mutex> lock(g_wear_grace_mutex);
    const auto target = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    if (target > g_wear_baseline_grace_until) {
        g_wear_baseline_grace_until = target;
    }
}

bool IsWearBaselineGraceActive(const nismara::core::TelemetrySnapshot& s) {
    // Only protect while vehicle is still essentially stationary at spawn/loading bay (< 5 km/h & < 0.05 km driven)
    if (s.speed_kmh >= 5.0f || s.job_driven_distance_km >= 0.05f) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_wear_grace_mutex);
    return std::chrono::steady_clock::now() < g_wear_baseline_grace_until;
}

void ResetPendingCollision() {
    std::lock_guard<std::mutex> lock(g_collision_mutex);
    g_pending_collision = PendingCollisionBucket{};
}

void RecomputeTrailerWearSummary(nismara::core::TelemetrySnapshot& s) {
    float max_chassis = 0.0f;
    float max_body = 0.0f;
    float max_wheels = 0.0f;
    for (size_t i = 0; i < nismara::core::kMaxTelemetryTrailers; ++i) {
        if (!s.trailer_unit_connected[i]) {
            continue;
        }
        max_chassis = std::max(max_chassis, s.trailer_unit_wear_chassis[i]);
        max_body = std::max(max_body, s.trailer_unit_wear_body[i]);
        max_wheels = std::max(max_wheels, s.trailer_unit_wear_wheels[i]);
    }
    s.wear_trailer_chassis = max_chassis;
    s.wear_trailer_body = max_body;
    s.wear_trailer_wheels = max_wheels;
    s.wear_trailer = std::max({max_chassis, max_body, max_wheels});
}

void ResetTrailerWearBaselines(nismara::core::TelemetrySnapshot& s) {
    s.job_prev_trailer_chassis.fill(-1.0f);
    s.job_prev_trailer_body.fill(-1.0f);
    s.job_prev_trailer_wheels.fill(-1.0f);
}

void ResetTrailerWearAccumulators(
    nismara::core::TelemetrySnapshot& s,
    float initial_damage = 0.0f) {
    s.job_accum_trailer_chassis.fill(initial_damage);
    s.job_accum_trailer_body.fill(initial_damage);
    s.job_accum_trailer_wheels.fill(0.0f);
    s.job_accum_trailer_damage = initial_damage;
}

void RecordCollisionWearDelta(
    int component_group, // 0 = truck/chassis, 1 = trailer, 2 = cargo
    float delta_pct,
    double pos_x,
    double pos_z) {
    if (delta_pct < 0.5f) {
        return; // Ignore gradual natural tire/engine wear
    }
    std::lock_guard<std::mutex> lock(g_collision_mutex);
    g_pending_collision.active = true;
    g_pending_collision.last_hit_time = std::chrono::steady_clock::now();
    g_pending_collision.x = static_cast<int32_t>(std::lround(pos_x));
    g_pending_collision.z = static_cast<int32_t>(std::lround(pos_z));
    if (component_group == 0) {
        g_pending_collision.chassis_delta_pct = std::max(g_pending_collision.chassis_delta_pct, delta_pct);
    } else if (component_group == 1) {
        g_pending_collision.trailer_delta_pct = std::max(g_pending_collision.trailer_delta_pct, delta_pct);
    } else if (component_group == 2) {
        g_pending_collision.cargo_delta_pct = std::max(g_pending_collision.cargo_delta_pct, delta_pct);
    }
}

void UpdateCumulativeWear(
    nismara::core::TelemetrySnapshot& s,
    float current_w,
    float& prev_w,
    float& accum_w,
    int comp_group) {
    // Only accumulate discrete incident/collision damage occurring DURING active driving:
    // - While paused or not yet spawned in the driving world (`is_paused || !is_driving_in_world`),
    //   SCS SDK may emit 0.0f placeholder ticks before restoring the truck/trailer's real pre-existing wear.
    //   Never seed a 0.0f baseline or log collision damage while paused/loading!
    // - During the short stationary spawn-settle grace window right after job start or trailer couple,
    //   silently seed `prev_w` with the true pre-existing wear without accumulating damage.
    // - `prev_w < 0.0f` is an uninitialized baseline sentinel (first valid driving sample).
    // - Natural road/mileage wear in ETS2/ATS (especially 1.49+ permanent wear) creeps up in tiny ticks (< 0.002 = 0.2%).
    // - Cargo (comp_group == 2) has no natural road wear, so any positive delta counts once seeded.
    // - Wheel/tire wear (`wear_wheels`, `wear_trailer_wheels`) is excluded from vehicle/trailer crash damage (Trucky parity).
    constexpr float kMinImpactWearDelta = 0.0005f; // 0.05% discrete jump per frame (ignores <0.001% natural road wear, catches multi-frame scrapes)
    const bool world_ready = !s.is_paused && s.is_driving_in_world;
    const bool in_spawn_grace = world_ready && IsWearBaselineGraceActive(s);

    if (!world_ready) {
        // While paused/loading (e.g. External Contract sync, WoT menu, TruckersMP connect),
        // never allow a transient 0.0f loading tick to overwrite an uninitialized (-1) sentinel
        // or lower prev_w prematurely; only track non-zero values silently if already seeded.
        if (prev_w >= 0.0f && current_w > 0.0f) {
            prev_w = current_w;
        }
        return;
    }
    if (prev_w < 0.0f || in_spawn_grace) {
        // First live frame in world (or stationary spawn-settle window right after job start / trailer couple):
        // seed true pre-existing wear baseline cleanly with zero fake collision damage.
        if (current_w > 0.0f || prev_w < 0.0f) {
            prev_w = current_w;
        }
        return;
    }
    if (s.job_active && current_w > prev_w) {
        const float delta = current_w - prev_w;
        const bool counts_as_damage = (comp_group == 2) ? (delta > 0.0f) : (delta >= kMinImpactWearDelta);
        const float max_accum = (comp_group == 2) ? 1.0f : 10.0f; // Cargo max 100%; vehicle/trailer cumulative up to 1000% across F7 repairs
        if (counts_as_damage) {
            accum_w = std::clamp(accum_w + delta, 0.0f, max_accum);
            if (delta * 100.0f >= 0.5f) {
                RecordCollisionWearDelta(comp_group, delta * 100.0f, s.pos_x, s.pos_z);
            }
        }
    }
    prev_w = current_w;
}

bool FlushPendingCollisionIfReady(bool force) {
    PendingCollisionBucket bucket{};
    {
        std::lock_guard<std::mutex> lock(g_collision_mutex);
        if (!g_pending_collision.active) {
            return false;
        }
        const float elapsed =
            std::chrono::duration<float>(std::chrono::steady_clock::now() - g_pending_collision.last_hit_time).count();
        if (!force && elapsed < 1.5f) {
            return false;
        }
        bucket = g_pending_collision;
        g_pending_collision = PendingCollisionBucket{};
    }

    const float total_diff = bucket.chassis_delta_pct + bucket.trailer_delta_pct + bucket.cargo_delta_pct;
    if (total_diff < 0.5f) {
        return false;
    }

    nismara::core::JobIncidentEvent ev{};
    ev.event_type = "collision";
    ev.created_at = FormatIsoUtcNow();
    ev.x = bucket.x;
    ev.z = bucket.z;
    ev.total_damage_diff = std::round(total_diff * 10.0f) / 10.0f;
    ev.chassis_damage = std::round(bucket.chassis_delta_pct * 10.0f) / 10.0f;
    ev.trailers_damage = std::round(bucket.trailer_delta_pct * 10.0f) / 10.0f;
    ev.cargo_damage = std::round(bucket.cargo_delta_pct * 10.0f) / 10.0f;

    bool pushed = false;
    nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
        if (s.job_active && s.job_incidents.size() < 200) {
            if (bucket.chassis_delta_pct > 0.0f) {
                s.job_accum_vehicle_damage = std::clamp(
                    std::max(s.job_accum_vehicle_damage, bucket.chassis_delta_pct / 100.0f),
                    0.0f,
                    10.0f);
            }
            if (bucket.trailer_delta_pct > 0.0f) {
                s.job_accum_trailer_damage = std::clamp(
                    std::max(s.job_accum_trailer_damage, bucket.trailer_delta_pct / 100.0f),
                    0.0f,
                    10.0f);
            }
            if (bucket.cargo_delta_pct > 0.0f) {
                s.job_accum_cargo_damage = std::clamp(
                    std::max(s.job_accum_cargo_damage, bucket.cargo_delta_pct / 100.0f),
                    0.0f,
                    1.0f);
            }
            s.job_incidents.push_back(ev);
            pushed = true;
        }
    });
    return pushed;
}

std::string ResolveFleetNumberFromAccount(const nismara::core::DriverAccountProfile& acc) {
    if (acc.active_fleet_index >= 0 &&
        static_cast<size_t>(acc.active_fleet_index) < acc.fleets.size()) {
        return acc.fleets[static_cast<size_t>(acc.active_fleet_index)].fleet_number;
    }
    return {};
}

std::string MapServerModeSimple(const std::string& server_mode) {
    if (server_mode == "TruckersMP") return "truckersmp";
    if (server_mode == "HaulMP") return "haulmp";
    if (server_mode == "SCS Convoy") return "convoy";
    return "sp";
}

void SaveLocalVaultCheckpointNow(const char* status_label = "Tersimpan Lokal") {
    try {
        if (!nismara::core::IsCompanionAppRunning()) return;
        const auto cfg = nismara::core::ConfigManager::Instance().GetConfig();
        if (cfg.driver_token.empty()) return;
        const auto snap = nismara::core::TelemetryState::Instance().GetSnapshot();
        if (!snap.job_active || !nismara::core::LocalJobVault::Instance().HasActiveJob()) return;
        const auto acc = nismara::core::TelemetryState::Instance().GetDriverAccount();
        const std::string fleet_num = ResolveFleetNumberFromAccount(acc);
        const std::string game_mode = MapServerModeSimple(snap.server_mode);

        if (nismara::core::LocalJobVault::Instance().AppendCheckpoint(snap, cfg.driver_token, fleet_num, game_mode)) {
            const int64_t now_sec = static_cast<int64_t>(std::time(nullptr));
            nismara::core::TelemetryState::Instance().Write([now_sec, status_label](nismara::core::TelemetrySnapshot& s) {
                s.last_checkpoint_driven_distance_km = s.job_driven_distance_km;
                s.last_checkpoint_time_sec = static_cast<float>(now_sec);
                s.job_pending_route_points.clear();
                s.checkpoint_status = status_label;
                s.checkpoint_status_timer = 4.0f;
            });
        }
    } catch (...) {}
}

void SaveCloudSnapshotHandoffNow(const char* status_label = nullptr) {
    try {
        if (!nismara::core::IsCompanionAppRunning()) return;
        const auto snap = nismara::core::TelemetryState::Instance().GetSnapshot();
        if (!snap.job_active || !nismara::core::LocalJobVault::Instance().HasActiveJob()) return;
        if (snap.active_job_db_id.empty()) return;

        const std::string game_mode = MapServerModeSimple(snap.server_mode);
        if (nismara::core::LocalJobVault::Instance().WriteCloudSnapshotHandoff(snap, game_mode)) {
            const int64_t now_sec = static_cast<int64_t>(std::time(nullptr));
            nismara::core::TelemetryState::Instance().Write([now_sec, status_label](nismara::core::TelemetrySnapshot& s) {
                s.last_cloud_snapshot_driven_km = s.job_driven_distance_km;
                s.last_cloud_snapshot_unix_sec = now_sec;
                if (status_label && status_label[0] != '\0') {
                    s.checkpoint_status = status_label;
                    s.checkpoint_status_timer = 4.0f;
                }
            });
        }
    } catch (...) {}
}

std::string NormalizeCompareToken(const std::string& raw) {
    size_t b = 0;
    while (b < raw.size() && std::isspace(static_cast<unsigned char>(raw[b]))) ++b;
    size_t e = raw.size();
    while (e > b && std::isspace(static_cast<unsigned char>(raw[e - 1]))) --e;
    std::string out = raw.substr(b, e - b);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool TryMatchCloudOngoingJob(
    const nismara::core::TelemetrySnapshot& snap,
    const nismara::core::CloudOngoingJobResume& cloud) {
    if (!cloud.valid || cloud.job_id.empty()) return false;

    const std::string snap_gid = (snap.game_id == "ats" || snap.game_id == "amtrucks") ? "2" : "1";
    const std::string cloud_gid = (cloud.game_id == "2" || cloud.game_id == "ats" || cloud.game_id == "amtrucks") ? "2" : "1";
    if (snap_gid != cloud_gid) return false;

    const std::string snap_cat = (snap.job_category == "coach" || snap.job_category == "car") ? snap.job_category : "truck";
    const std::string cloud_cat = (cloud.job_category == "coach" || cloud.job_category == "car") ? cloud.job_category : "truck";
    if (snap_cat != cloud_cat) return false;

    if (NormalizeCompareToken(snap.origin_city) != NormalizeCompareToken(cloud.source_city)) return false;
    if (NormalizeCompareToken(snap.destination_city) != NormalizeCompareToken(cloud.destination_city)) return false;

    if (snap_cat != "coach" && !cloud.cargo_id.empty() && !snap.cargo_id.empty()) {
        if (NormalizeCompareToken(snap.cargo_id) != NormalizeCompareToken(cloud.cargo_id)) {
            return false;
        }
    }
    return true;
}

void ApplyLocalVaultResumeToSnapshot(
    nismara::core::TelemetrySnapshot& s,
    const nismara::core::LocalVaultResumeData& r) {
    s.active_client_job_uuid = r.client_job_uuid;
    s.active_job_resumed_from_cloud = r.resumed_from_cloud;
    s.active_job_draft_route_url = r.draft_route_url;
    if (r.resumed_from_cloud) {
        s.active_job_locked_price = r.locked_cargo_price;
        s.active_job_is_special = r.is_special_contract;
    }
    if (!r.server_job_id.empty()) {
        s.active_job_db_id = r.server_job_id;
        s.active_job_sync_status = r.resumed_from_cloud
                                       ? ("Cloud Resumed Job #" + r.server_job_id)
                                       : ("Resumed Job #" + r.server_job_id);
    } else {
        s.active_job_sync_status = "Resumed Lokal (Offline)";
    }
    if (r.started_at_sec > 0) {
        s.job_start_timestamp_sec = r.started_at_sec;
    }
    s.job_resumed_driven_distance_km = static_cast<float>(r.driven_distance_km);
    s.job_session_start_odometer_km = s.odometer_km;
    s.job_last_odometer_km = -1.0f; // Seed cleanly on first live odometer tick after resume
    s.job_driven_distance_km = s.job_resumed_driven_distance_km;
    s.last_checkpoint_driven_distance_km = s.job_resumed_driven_distance_km;
    s.last_cloud_snapshot_driven_km = s.job_resumed_driven_distance_km;
    s.last_cloud_snapshot_unix_sec = static_cast<int64_t>(std::time(nullptr));
    s.job_fuel_consumed_liters = static_cast<float>(r.fuel_used_liters);
    s.job_max_speed_kmh = std::max(s.job_max_speed_kmh, r.max_speed_kmh);
    s.job_average_speed_kmh = r.average_speed_kmh;
    s.job_accum_vehicle_damage = std::max(s.job_accum_vehicle_damage, r.accum_vehicle_damage);
    s.job_accum_trailer_damage = std::max(s.job_accum_trailer_damage, r.accum_trailer_damage);
    s.job_accum_cargo_damage = std::max(s.job_accum_cargo_damage, r.accum_cargo_damage);
    // Reset wear baselines to uninitialized sentinel (-1) so first post-resume telemetry tick seeds baseline
    // without counting pre-existing truck/trailer wear as new crash damage.
    s.job_prev_wear_engine = -1.0f;
    s.job_prev_wear_transmission = -1.0f;
    s.job_prev_wear_cabin = -1.0f;
    s.job_prev_wear_chassis = -1.0f;
    s.job_prev_wear_wheels = -1.0f;
    ResetTrailerWearBaselines(s);
    s.job_prev_cargo_damage = -1.0f;
    ArmWearBaselineGraceWindow(3);
    s.job_accum_wear_engine = s.job_accum_vehicle_damage;
    s.job_accum_wear_transmission = s.job_accum_vehicle_damage;
    s.job_accum_wear_cabin = s.job_accum_vehicle_damage;
    s.job_accum_wear_chassis = s.job_accum_vehicle_damage;
    s.job_accum_wear_wheels = 0.0f;
    ResetTrailerWearAccumulators(s, s.job_accum_trailer_damage);
    s.hardcore_eligible_at_start = r.hardcore_eligible_at_start;
    if (r.hardcore_disqualified) {
        s.hardcore_disqualified = true;
        if (!r.hardcore_disqualify_reason.empty()) {
            s.hardcore_disqualify_reason = r.hardcore_disqualify_reason;
        }
    }
    s.hardcore_speeding_seconds = r.speeding_seconds;
    s.sustained_race_miles = r.sustained_race_miles;
    s.sustained_invalid_stats = r.sustained_invalid_stats;
    s.max_continuous_overspeed_sec = r.max_continuous_overspeed_sec;
    s.max_continuous_invalid_sec = r.max_continuous_invalid_sec;
    s.comfort_score = r.comfort_score;
    s.max_lateral_g = r.max_lateral_g;
    s.max_braking_g = r.max_braking_g;
    s.harsh_braking_count = r.harsh_braking_count;
    s.sharp_turn_count = r.sharp_turn_count;
    s.hard_accel_count = r.hard_accel_count;
    if (s.job_category == "coach") {
        if (!r.coach_stops.empty()) {
            s.coach_stops = r.coach_stops;
        }
        s.coach_current_stage = std::max(s.coach_current_stage, r.coach_current_stage);
        s.coach_satisfaction = r.coach_satisfaction;
        s.coach_min_satisfaction = r.coach_min_satisfaction;
    }
    s.job_fines = r.fines;
    s.job_incidents = r.incidents;
    s.job_route_points = r.route_path;
    s.job_pending_route_points.clear();
    if (!s.job_route_points.empty()) {
        s.route_last_recorded_x = static_cast<double>(s.job_route_points.back().x);
        s.route_last_recorded_z = static_cast<double>(s.job_route_points.back().z);
        s.route_has_initial_point = true;
    }
}

// ============================================================================
// Deferred Companion Subsystems & Initial Hardcore Scan (Standby Mode - Opsi A)
// ============================================================================
void RunInitialHardcoreScan() {
    try {
        const auto game_docs = nismara::core::ConfigManager::Instance().GetGameUserDataDirectory();
        const auto hc_status = nismara::core::ProfileValidator::ScanProfileSettings(game_docs);
        g_last_logged_hc_summary = hc_status.GetSummaryReason(false) +
            "|" + (hc_status.active_config_local_path.empty() ? "none" : hc_status.active_config_local_path);
        nismara::core::Logger::Instance().Info(
            "HARDCORE",
            "Initial scan (" + game_docs.string() + "): " + hc_status.GetSummaryReason(false) +
                " | profile_cfg=" + (hc_status.active_config_local_path.empty() ? "none" : hc_status.active_config_local_path));
        nismara::core::TelemetryState::Instance().Write([&hc_status](nismara::core::TelemetrySnapshot& s) {
            s.hardcore_profile_scanned = true;
            if (!hc_status.active_config_local_path.empty()) {
                std::error_code ec;
                const auto p = std::filesystem::path(hc_status.active_config_local_path).parent_path();
                if (!p.empty() && std::filesystem::exists(p, ec)) {
                    s.active_profile_dir = p.string();
                }
            }
            s.hc_traffic_ok = hc_status.traffic_ok;
            s.hc_fatigue_ok = hc_status.fatigue_ok;
            s.hc_police_ok = hc_status.police_ok;
            s.hc_parking_ok = hc_status.parking_ok;
            s.hc_road_events_ok = hc_status.road_events_ok;
            s.hc_rain_prob_ok = hc_status.rain_prob_ok;
            s.hc_advanced_coupling_ok = hc_status.advanced_coupling_ok;
            s.hc_fuel_simulation_ok = hc_status.fuel_simulation_ok;
            s.hc_air_brake_ok = hc_status.air_brake_ok;
            s.hc_forbidden_mods_found = hc_status.has_forbidden_mods;
            s.hc_forbidden_mods_list.clear();
            if (hc_status.has_forbidden_mods && !hc_status.forbidden_mods.empty()) {
                for (size_t i = 0; i < hc_status.forbidden_mods.size(); ++i) {
                    if (i > 0) s.hc_forbidden_mods_list += ", ";
                    s.hc_forbidden_mods_list += hc_status.forbidden_mods[i];
                }
            }
        });
    } catch (...) {}
}

void EnsureCompanionSubsystemsStarted() {
    // All subsystem initializers are idempotent, so this safely handles both
    // normal startup (Companion already open) and late wake-up (Companion opened mid-game).
    try {
        nismara::hooks::Dx11Hook::Instance().StartAsync();
        nismara::hooks::ControllerHotkey::Instance().Start();
    } catch (...) {}

    try {
        nismara::core::ServerDetector::Instance().Initialize();
        nismara::core::ServerDetector::Instance().RequestImmediateScan();
    } catch (...) {}

    try {
        nismara::core::DiscordRpc::Instance().Initialize();
    } catch (...) {}

    try {
        nismara::core::RadioLink::Instance().Start();
        nismara::core::StoringLink::Instance().Start();
    } catch (...) {}

    const auto snap_hc = nismara::core::TelemetryState::Instance().GetSnapshot();
    if (!snap_hc.hardcore_profile_scanned) {
        RunInitialHardcoreScan();
    }

    try {
        const int32_t pending_cnt = nismara::core::LocalJobVault::Instance().CountPendingOutbox();
        nismara::core::TelemetryState::Instance().Write([pending_cnt](nismara::core::TelemetrySnapshot& s) {
            s.pending_offline_jobs_count = pending_cnt;
        });
        if (!nismara::core::ConfigManager::Instance().GetConfig().driver_token.empty()) {
            nismara::core::ApiClient::Instance().SyncAccountAsync();
            if (pending_cnt > 0) {
                nismara::core::ApiClient::Instance().FlushPendingOutboxAsync();
            }
        }
    } catch (...) {}

    nismara::core::DiscordRpc::Instance().NotifyStateChanged();
}

// ============================================================================
// Background Live Map Heartbeat Thread (keeps marker visible while AFK/Paused)
// ============================================================================
std::atomic<bool> g_live_heartbeat_stop{false};
std::mutex g_live_heartbeat_mutex;
std::condition_variable g_live_heartbeat_cv;
std::thread g_live_heartbeat_thread;

void LiveHeartbeatLoop() {
    try {
        auto last_ping = std::chrono::steady_clock::now() - std::chrono::seconds(15);
        bool prev_companion_ok = nismara::core::IsCompanionAppRunning();
        while (!g_live_heartbeat_stop.load()) {
            {
                std::unique_lock<std::mutex> lock(g_live_heartbeat_mutex);
                g_live_heartbeat_cv.wait_for(lock, std::chrono::milliseconds(1000), [] {
                    return g_live_heartbeat_stop.load();
                });
            }
            if (g_live_heartbeat_stop.load()) break;

            const bool companion_ok = nismara::core::IsCompanionAppRunning();
            if (companion_ok != prev_companion_ok) {
                prev_companion_ok = companion_ok;
                if (!companion_ok) {
                    nismara::core::Logger::Instance().Info(
                        "GATEKEEPER",
                        "Nismara Companion closed - pausing Discord RPC, Live Map, Overlay, and job tracking");
                    nismara::core::RadioLink::Instance().SetKeyboardPtt(false);
                    nismara::core::RadioLink::Instance().SetControllerPtt(false);
                    nismara::core::RadioLink::Instance().SetRunning(false);
                    if (nismara::ui::TabletGui::Instance().IsVisible()) {
                        nismara::ui::TabletGui::Instance().SetVisible(false);
                        nismara::hooks::Dx11Hook::Instance().OnOverlayVisibilityChanged(false);
                    }
                    nismara::core::DiscordRpc::Instance().NotifyStateChanged();
                } else {
                    nismara::core::Logger::Instance().Info(
                        "GATEKEEPER",
                        "Nismara Companion detected - waking up tracker plugin");
                    nismara::core::ConfigManager::Instance().Load();
                    EnsureCompanionSubsystemsStarted();
                }
            }

            if (!companion_ok) {
                continue;
            }

            const auto snap = nismara::core::TelemetryState::Instance().GetSnapshot();
            const bool present_in_world =
                snap.sdk_active &&
                !snap.truck_in_game_id.empty() &&
                snap.game_time_minutes > 0 &&
                (std::abs(snap.pos_x) > 1.0 || std::abs(snap.pos_z) > 1.0);
            if (!present_in_world) {
                continue;
            }

            const bool effective_paused = snap.is_paused || !snap.is_driving_in_world;
            const float required_interval = effective_paused ? 10.0f : 3.0f;
            const auto now = std::chrono::steady_clock::now();
            const float elapsed = std::chrono::duration<float>(now - last_ping).count();
            if (elapsed < required_interval) {
                continue;
            }
            last_ping = now;

            const auto acc = nismara::core::TelemetryState::Instance().GetDriverAccount();
            const std::string fleet_num = ResolveFleetNumberFromAccount(acc);

            nismara::core::LiveTelemetryRequest live_req;
            live_req.game_id = (snap.game_id == "ats" || snap.game_id == "amtrucks") ? "2" : "1";
            live_req.map_id = snap.is_map_mod
                ? snap.active_map_id
                : (live_req.game_id == "2" ? "ats" : "ets2");
            live_req.map_name = snap.is_map_mod
                ? (snap.active_map_name.empty() ? snap.active_map_id : snap.active_map_name)
                : (live_req.game_id == "2" ? "ATS" : "ETS2");
            live_req.job_id = snap.job_active ? snap.active_job_db_id : "";
            live_req.fleet_number = fleet_num;
            live_req.job_category = snap.job_category;
            std::string veh_type = (snap.job_category == "coach")
                ? "bus"
                : ((snap.job_category == "car") ? "car" : "truck");
            if (acc.active_fleet_index >= 0 &&
                static_cast<size_t>(acc.active_fleet_index) < acc.fleets.size()) {
                std::string mt = acc.fleets[static_cast<size_t>(acc.active_fleet_index)].model_type;
                std::transform(mt.begin(), mt.end(), mt.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                if (mt == "bus" || mt == "coach") {
                    veh_type = "bus";
                } else if (mt == "car") {
                    veh_type = "car";
                }
            }
            if (veh_type == "truck") {
                std::string veh_sig = snap.truck_in_game_id + " " + snap.truck_brand + " " + snap.truck_name;
                std::transform(veh_sig.begin(), veh_sig.end(), veh_sig.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                if (veh_sig.find("coach") != std::string::npos ||
                    veh_sig.find("lions_24") != std::string::npos ||
                    veh_sig.find("tourismo") != std::string::npos ||
                    veh_sig.find("skyliner") != std::string::npos ||
                    veh_sig.find("tourliner") != std::string::npos ||
                    veh_sig.find("irizar") != std::string::npos ||
                    veh_sig.find("touring") != std::string::npos ||
                    veh_sig.find("setra") != std::string::npos ||
                    veh_sig.find("bus") != std::string::npos) {
                    veh_type = "bus";
                } else if (live_req.game_id == "2" &&
                           (veh_sig.find("ford.") != std::string::npos ||
                            veh_sig.find("dodge.") != std::string::npos ||
                            veh_sig.find("ram.") != std::string::npos ||
                            veh_sig.find("chevrolet.") != std::string::npos ||
                            veh_sig.find("nissan.") != std::string::npos ||
                            veh_sig.find("toyota.") != std::string::npos ||
                            veh_sig.find("jeep.") != std::string::npos ||
                            veh_sig.find("car") != std::string::npos)) {
                    veh_type = "car";
                }
            }
            live_req.vehicle_type = veh_type;
            live_req.passenger_satisfaction = snap.coach_satisfaction * 100.0f;
            live_req.x = snap.pos_x;
            live_req.y = snap.pos_y;
            live_req.z = snap.pos_z;
            live_req.speed = effective_paused ? 0.0f : snap.speed_kmh;
            live_req.heading = snap.heading_deg;
            live_req.gear = snap.current_gear;
            live_req.driven_distance_km = snap.job_driven_distance_km;
            live_req.is_paused = effective_paused;
            live_req.server_type = snap.server_mode;
            live_req.server_name = snap.server_name;
            if (snap.job_active) {
                live_req.source_city = snap.origin_city;
                live_req.destination_city = snap.destination_city;
                live_req.cargo_name = snap.cargo_name;
                live_req.planned_distance_km = snap.planned_distance_km;
                live_req.remaining_distance_km =
                    static_cast<uint32_t>(std::max(0.0f, snap.navigation_distance_m / 1000.0f));
            }

            nismara::core::ApiClient::Instance().PostLiveTelemetryAsync(live_req);
        }
    } catch (...) {}
}

void StartLiveHeartbeatThread() {
    g_live_heartbeat_stop.store(false);
    if (g_live_heartbeat_thread.joinable()) {
        g_live_heartbeat_stop.store(true);
        g_live_heartbeat_cv.notify_all();
        g_live_heartbeat_thread.join();
        g_live_heartbeat_stop.store(false);
    }
    g_live_heartbeat_thread = std::thread(LiveHeartbeatLoop);
}

void StopLiveHeartbeatThread() {
    g_live_heartbeat_stop.store(true);
    g_live_heartbeat_cv.notify_all();
    if (g_live_heartbeat_thread.joinable()) {
        g_live_heartbeat_thread.join();
    }
}

std::string CapitalizeStopType(const std::string& raw) {
    if (raw.empty()) {
        return "City";
    }
    std::string out = raw;
    if (out[0] >= 'a' && out[0] <= 'z') {
        out[0] = static_cast<char>(out[0] - ('a' - 'A'));
    }
    return out;
}

std::string FormatBusMarket(const std::string& raw) {
    if (raw == "tourist_job" || raw == "Bus Tourist Job") {
        return "Bus Tourist Job";
    }
    if (raw == "quick_job" || raw == "Bus Quick Job") {
        return "Bus Quick Job";
    }
    return "Bus Company Job";
}

bool AreHardcoreSettingsValid(
    const nismara::core::HardcoreProfileStatus& hc,
    bool is_coach) {
    const bool base_ok =
        hc.traffic_ok &&
        hc.fatigue_ok &&
        hc.police_ok &&
        hc.parking_ok &&
        hc.road_events_ok &&
        hc.rain_prob_ok &&
        hc.fuel_simulation_ok &&
        hc.air_brake_ok &&
        !hc.has_forbidden_mods;
    return is_coach ? base_ok : (base_ok && hc.advanced_coupling_ok);
}

bool AreSnapshotHardcoreSettingsValid(
    const nismara::core::TelemetrySnapshot& s,
    bool is_coach) {
    const bool base_ok =
        s.hc_traffic_ok &&
        s.hc_fatigue_ok &&
        s.hc_police_ok &&
        s.hc_parking_ok &&
        s.hc_road_events_ok &&
        s.hc_rain_prob_ok &&
        s.hc_fuel_simulation_ok &&
        s.hc_air_brake_ok &&
        !s.hc_forbidden_mods_found;
    return is_coach ? base_ok : (base_ok && s.hc_advanced_coupling_ok);
}

void ResetSpeedAndComfortCounters(nismara::core::TelemetrySnapshot& s) {
    s.overspeed_continuous_sec = 0.0f;
    s.max_continuous_overspeed_sec = 0.0f;
    s.sustained_race_miles = false;
    s.invalid_speed_continuous_sec = 0.0f;
    s.max_continuous_invalid_sec = 0.0f;
    s.sustained_invalid_stats = false;
    s.job_speed_weighted_sum = 0.0;
    s.job_speed_sample_sec = 0.0;
    s.job_average_speed_kmh = 0.0f;

    s.current_lateral_g = 0.0f;
    s.current_longitudinal_g = 0.0f;
    s.max_lateral_g = 0.0f;
    s.max_braking_g = 0.0f;
    s.harsh_braking_count = 0;
    s.sharp_turn_count = 0;
    s.hard_accel_count = 0;
    s.comfort_score = 100.0f;
}

bool GetBoolAttribute(
    const scs_named_value_t* attributes,
    const char* name,
    bool fallback = false) {
    const auto* attr = FindNamedAttr(attributes, name, SCS_U32_NIL, SCS_VALUE_TYPE_bool);
    return attr ? (attr->value.value_bool.value != 0) : fallback;
}

int64_t GetS64Attribute(
    const scs_named_value_t* attributes,
    const char* name,
    int64_t fallback = 0) {
    const auto* attr = FindNamedAttr(attributes, name, SCS_U32_NIL, SCS_VALUE_TYPE_s64);
    if (attr) {
        return attr->value.value_s64.value;
    }
    const auto* attr_u64 = FindNamedAttr(attributes, name, SCS_U32_NIL, SCS_VALUE_TYPE_u64);
    if (attr_u64) {
        return static_cast<int64_t>(attr_u64->value.value_u64.value);
    }
    return fallback;
}

uint64_t GetU64Attribute(
    const scs_telemetry_configuration_t& config,
    const char* name,
    uint64_t fallback = 0) {
    const auto* attr = FindAttribute(config, name, SCS_U32_NIL, SCS_VALUE_TYPE_u64);
    if (attr) {
        return attr->value.value_u64.value;
    }
    const auto* attr_s64 = FindAttribute(config, name, SCS_U32_NIL, SCS_VALUE_TYPE_s64);
    if (attr_s64 && attr_s64->value.value_s64.value > 0) {
        return static_cast<uint64_t>(attr_s64->value.value_s64.value);
    }
    return fallback;
}

std::string MapServerModeToGameMode(const std::string& server_mode) {
    if (server_mode == "TruckersMP") {
        return "truckersmp";
    }
    if (server_mode == "HaulMP") {
        return "haulmp";
    }
    return "sp";
}

// ============================================================================
// Pending Pickup Gate (matches Trucky / SCS cargo.loaded & trailer_connected)
// ============================================================================
struct PendingJobContract {
    bool active{false};
    bool is_car_job{false};
    std::string cargo_id{};
    std::string cargo{};
    float mass{0.0f};
    std::string src_city{};
    std::string src_comp{};
    std::string src_comp_id{};
    std::string dst_city{};
    std::string dst_comp{};
    std::string dst_comp_id{};
    uint32_t deadline{0};
    uint64_t income{0};
    uint32_t planned_km{0};
    bool special_job{false};
    std::string market{};
    bool cargo_loaded{true};
    bool requires_trailer_couple{false};
};

PendingJobContract g_pending_job{};
std::mutex g_pending_job_mutex;

void ClearPendingJobContract() {
    std::lock_guard<std::mutex> lock(g_pending_job_mutex);
    g_pending_job = PendingJobContract{};
}

bool HasPendingJobContract() {
    std::lock_guard<std::mutex> lock(g_pending_job_mutex);
    return g_pending_job.active;
}

bool DoesMarketRequireTrailerPickup(const std::string& market, bool is_car_job) {
    if (is_car_job) return false;
    return market == "freight_market" ||
           market == "external_contracts" ||
           market == "cargo_market" ||
           market == "external_market";
}

void ActivateJobContract(const PendingJobContract& job);

// ============================================================================
// Periodic Channel Callbacks
// ============================================================================

SCSAPI_VOID OnChannelSpeed(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float mps = value->value_float.value;
    static auto last_speed_sample = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::chrono::duration<float>(now - last_speed_sample).count();
    last_speed_sample = now;

    bool newly_race_miles = false;
    bool newly_invalid_stats = false;
    float triggered_speed_kmh = 0.0f;
    float triggered_limit_kmh = 0.0f;

    nismara::core::TelemetryState::Instance().Write([mps, dt, &newly_race_miles, &newly_invalid_stats, &triggered_speed_kmh, &triggered_limit_kmh](nismara::core::TelemetrySnapshot& s) {
        s.speed_mps = mps;
        s.speed_kmh = std::fabs(mps) * 3.6f;
        if (s.job_active && !s.is_paused) {
            if (s.speed_kmh > s.job_max_speed_kmh) {
                s.job_max_speed_kmh = s.speed_kmh;
            }
            const bool valid_dt = (dt > 0.0f && dt < 1.0f);
            if (valid_dt) {
                if (s.speed_kmh > 1.0f) {
                    s.job_speed_weighted_sum += static_cast<double>(s.speed_kmh) * static_cast<double>(dt);
                    s.job_speed_sample_sec += static_cast<double>(dt);
                    if (s.job_speed_sample_sec > 0.0) {
                        s.job_average_speed_kmh = static_cast<float>(s.job_speed_weighted_sum / s.job_speed_sample_sec);
                    }
                }
                // Hardcore speeding check: road limit > 40 km/h, tolerance 5 km/h
                if (s.speed_limit_kmh > 40.0f && s.speed_kmh > (s.speed_limit_kmh + 5.0f)) {
                    s.hardcore_speeding_seconds += dt;
                }
            }

            // Universal Speed Cooldown (Grace Windows):
            // - Truck ETS2:     Real <= 100 km/h, Race > 100 km/h (>20s), Invalid > 180 km/h (>10s)
            // - Truck ATS:      Real <= 130 km/h, Race > 130 km/h (>20s), Invalid > 180 km/h (>10s)
            // - Coaches:        Real <= 110 km/h, Race > 110 km/h (>20s), Invalid > 180 km/h (>10s)
            // - Road Trip ATS:  Real <= 140 km/h (87 mph), Race > 140 km/h (>20s), Invalid > 180 km/h (112 mph, >10s)
            const bool is_coach = (s.job_category == "coach");
            const bool is_car = (s.job_category == "car");
            const bool is_ats = (s.game_id == "ats" || s.game_id == "amtrucks");
            const float real_miles_limit = is_car ? 140.0f : (is_coach ? 110.0f : (is_ats ? 130.0f : 100.0f));
            const float invalid_limit = 180.0f;

            if (s.speed_kmh > real_miles_limit) {
                if (valid_dt) {
                    s.overspeed_continuous_sec += dt;
                    if (s.overspeed_continuous_sec > s.max_continuous_overspeed_sec) {
                        s.max_continuous_overspeed_sec = s.overspeed_continuous_sec;
                    }
                }
                if (s.overspeed_continuous_sec > s.speed_grace_limit_sec) {
                    if (!s.sustained_race_miles) {
                        newly_race_miles = true;
                        triggered_speed_kmh = s.speed_kmh;
                        triggered_limit_kmh = real_miles_limit;
                    }
                    s.sustained_race_miles = true;
                    if (!s.hardcore_disqualified) {
                        s.hardcore_disqualified = true;
                        s.hardcore_disqualify_reason = is_car
                            ? "Kecepatan melebihi 87 mph / 140 km/h > 20 detik (Bukan Road Trip Real Miles)"
                            : (is_coach
                                   ? "Kecepatan melebihi 110 km/h > 20 detik (Bukan Coaches Real Miles)"
                                   : (is_ats
                                          ? "Kecepatan melebihi 80 mph / 130 km/h > 20 detik (Bukan Real Miles)"
                                          : "Kecepatan melebihi 100 km/h > 20 detik (Bukan Real Miles)"));
                    }
                }
            } else {
                s.overspeed_continuous_sec = 0.0f;
            }

            if (s.speed_kmh > invalid_limit) {
                if (valid_dt) {
                    s.invalid_speed_continuous_sec += dt;
                    if (s.invalid_speed_continuous_sec > s.max_continuous_invalid_sec) {
                        s.max_continuous_invalid_sec = s.invalid_speed_continuous_sec;
                    }
                }
                if (s.invalid_speed_continuous_sec > s.invalid_grace_limit_sec) {
                    if (!s.sustained_invalid_stats) {
                        newly_invalid_stats = true;
                        triggered_speed_kmh = s.speed_kmh;
                    }
                    s.sustained_invalid_stats = true;
                    if (!s.hardcore_disqualified) {
                        s.hardcore_disqualified = true;
                        s.hardcore_disqualify_reason = "Kecepatan melebihi 180 km/h > 10 detik (Invalid Stats)";
                    }
                }
            } else {
                s.invalid_speed_continuous_sec = 0.0f;
            }
        } else {
            s.overspeed_continuous_sec = 0.0f;
            s.invalid_speed_continuous_sec = 0.0f;
        }
    });

    if (newly_race_miles) {
        nismara::core::Logger::Instance().Warn(
            "SPEED",
            "Race Miles latched: speed=" + std::to_string(static_cast<int>(triggered_speed_kmh)) +
                " km/h > " + std::to_string(static_cast<int>(triggered_limit_kmh)) + " km/h for >20s (Hardcore disqualified)");
    }
    if (newly_invalid_stats) {
        nismara::core::Logger::Instance().Warn(
            "SPEED",
            "Invalid Stats latched: speed=" + std::to_string(static_cast<int>(triggered_speed_kmh)) +
                " km/h > 180 km/h for >10s (Hardcore disqualified)");
    }
}

SCSAPI_VOID OnChannelBusSatisfaction(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float sat = std::clamp(value->value_float.value, 0.0f, 1.0f);
    nismara::core::TelemetryState::Instance().Write([sat](nismara::core::TelemetrySnapshot& s) {
        if (s.job_active && s.job_category == "coach") {
            s.coach_satisfaction = sat;
            if (!s.coach_has_satisfaction_sample) {
                s.coach_has_satisfaction_sample = true;
                s.coach_min_satisfaction = sat;
            } else {
                s.coach_min_satisfaction = std::min(s.coach_min_satisfaction, sat);
            }
        }
    });
}

SCSAPI_VOID OnChannelLinearAcceleration(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_fvector) {
        return;
    }
    constexpr float kGravity = 9.80665f;
    const float lat_g = std::fabs(value->value_fvector.x) / kGravity;
    const float long_g = value->value_fvector.z / kGravity; // +z = braking/backward, -z = forward accel

    static auto last_harsh_brake = std::chrono::steady_clock::time_point{};
    static auto last_sharp_turn = std::chrono::steady_clock::time_point{};
    static auto last_hard_accel = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();

    nismara::core::TelemetryState::Instance().Write([lat_g, long_g, now](nismara::core::TelemetrySnapshot& s) {
        s.current_lateral_g = lat_g;
        s.current_longitudinal_g = long_g;

        if (!s.job_active || s.is_paused || s.speed_kmh <= 5.0f) {
            return;
        }

        if (lat_g > s.max_lateral_g) {
            s.max_lateral_g = lat_g;
        }
        if (long_g > 0.0f && long_g > s.max_braking_g) {
            s.max_braking_g = long_g;
        }

        const auto elapsed_sec = [now](const std::chrono::steady_clock::time_point& tp) {
            return (tp.time_since_epoch().count() == 0)
                       ? 999.0f
                       : std::chrono::duration<float>(now - tp).count();
        };

        const bool is_car_comfort = (s.job_category == "car");
        const float brake_thresh = is_car_comfort ? 0.55f : 0.45f;
        const float turn_thresh = is_car_comfort ? 0.45f : 0.35f;
        const float accel_thresh = is_car_comfort ? -0.45f : -0.35f;

        if (long_g > brake_thresh && elapsed_sec(last_harsh_brake) >= 3.0f) {
            last_harsh_brake = now;
            s.harsh_braking_count += 1;
        }
        if (lat_g > turn_thresh && elapsed_sec(last_sharp_turn) >= 3.0f) {
            last_sharp_turn = now;
            s.sharp_turn_count += 1;
        }
        if (long_g < accel_thresh && elapsed_sec(last_hard_accel) >= 3.0f) {
            last_hard_accel = now;
            s.hard_accel_count += 1;
        }

        const float penalty_score =
            static_cast<float>(s.harsh_braking_count) * 4.0f +
            static_cast<float>(s.sharp_turn_count) * 3.0f +
            static_cast<float>(s.hard_accel_count) * 2.0f;
        s.comfort_score = std::clamp(100.0f - penalty_score, 0.0f, 100.0f);
    });
}

SCSAPI_VOID OnChannelRpm(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float rpm = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([rpm](nismara::core::TelemetrySnapshot& s) {
        s.engine_rpm = rpm;
    });
}

SCSAPI_VOID OnChannelEngineGear(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_s32) {
        return;
    }
    const int32_t gear = value->value_s32.value;
    nismara::core::TelemetryState::Instance().Write([gear](nismara::core::TelemetrySnapshot& s) {
        s.current_gear = gear;
    });
}

SCSAPI_VOID OnChannelDisplayedGear(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_s32) {
        return;
    }
    const int32_t gear = value->value_s32.value;
    nismara::core::TelemetryState::Instance().Write([gear](nismara::core::TelemetrySnapshot& s) {
        s.displayed_gear = gear;
    });
}

SCSAPI_VOID OnChannelEngineEnabled(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool enabled = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([enabled](nismara::core::TelemetrySnapshot& s) {
        s.engine_running = enabled;
    });
}

SCSAPI_VOID OnChannelElectricEnabled(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool enabled = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([enabled](nismara::core::TelemetrySnapshot& s) {
        s.electric_enabled = enabled;
    });
}

SCSAPI_VOID OnChannelFuelAmount(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float liters = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([liters](nismara::core::TelemetrySnapshot& s) {
        if (s.job_active && s.job_last_fuel_liters > 0.0f && liters < s.job_last_fuel_liters) {
            const float delta = s.job_last_fuel_liters - liters;
            if (delta < 50.0f) { // Ignore truck switch jumps
                s.job_fuel_consumed_liters += delta;
            }
        }
        s.job_last_fuel_liters = liters;
        s.fuel_current = liters;
    });
}

SCSAPI_VOID OnChannelFuelRange(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float range_km = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([range_km](nismara::core::TelemetrySnapshot& s) {
        s.fuel_range_km = range_km;
    });
}

SCSAPI_VOID OnChannelOdometer(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float odo = value->value_float.value;
    float ignored_jump_delta = 0.0f;
    float ignored_jump_from = 0.0f;

    nismara::core::TelemetryState::Instance().Write([odo, &ignored_jump_delta, &ignored_jump_from](nismara::core::TelemetrySnapshot& s) {
        if (s.job_active || !s.active_job_db_id.empty()) {
            if (s.job_session_start_odometer_km <= 0.0f && odo > 0.0f) {
                s.job_session_start_odometer_km = odo;
            }
            if (s.job_start_odometer_km <= 0.0f && odo > 0.0f) {
                s.job_start_odometer_km = odo;
            }

            // Safe delta-per-tick accumulation (immune to Quick Job / HaulMP Courier Van vehicle swaps
            // where the rented vehicle has a totally different odometer than the player's previous truck).
            if (s.job_last_odometer_km < 0.0f) {
                if (odo > 0.0f) {
                    s.job_last_odometer_km = odo;
                }
            } else if (odo > s.job_last_odometer_km) {
                const float delta = odo - s.job_last_odometer_km;
                // A single telemetry tick (~60Hz) cannot legitimately move >= 5 km;
                // anything >= 5 km is a vehicle swap or save/teleport jump and must re-baseline.
                if (delta < 5.0f) {
                    s.job_driven_distance_km += delta;
                } else {
                    ignored_jump_delta = delta;
                    ignored_jump_from = s.job_last_odometer_km;
                }
                s.job_last_odometer_km = odo;
            } else if (odo < s.job_last_odometer_km) {
                // Odometer dropped (swapped to a newer/lower-mileage vehicle) -> re-baseline immediately
                s.job_last_odometer_km = odo;
            }
        } else {
            s.job_last_odometer_km = -1.0f;
        }
        s.odometer_km = odo;
    });

    if (ignored_jump_delta >= 5.0f) {
        nismara::core::Logger::Instance().Warn(
            "ODOMETER",
            "Ignored sudden odometer jump during job (" +
                std::to_string(static_cast<int>(std::round(ignored_jump_from))) + " -> " +
                std::to_string(static_cast<int>(std::round(odo))) + " km, delta=" +
                std::to_string(static_cast<int>(std::round(ignored_jump_delta))) + " km)");
    }
}

SCSAPI_VOID OnChannelParkingBrake(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool active = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([active](nismara::core::TelemetrySnapshot& s) {
        s.parking_brake = active;
    });
}

SCSAPI_VOID OnChannelCruiseControl(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float cc_mps = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([cc_mps](nismara::core::TelemetrySnapshot& s) {
        s.cruise_control_kmh = std::fabs(cc_mps) * 3.6f;
    });
}

SCSAPI_VOID OnChannelMotorBrake(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool active = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([active](nismara::core::TelemetrySnapshot& s) {
        s.motor_brake = active;
    });
}

SCSAPI_VOID OnChannelRetarder(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_u32) {
        return;
    }
    const uint32_t level = value->value_u32.value;
    nismara::core::TelemetryState::Instance().Write([level](nismara::core::TelemetrySnapshot& s) {
        s.retarder_level = level;
    });
}

SCSAPI_VOID OnChannelHighBeam(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool active = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([active](nismara::core::TelemetrySnapshot& s) {
        s.light_high_beam = active;
    });
}

SCSAPI_VOID OnChannelHazard(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool active = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([active](nismara::core::TelemetrySnapshot& s) {
        s.hazard_warning = active;
    });
}

SCSAPI_VOID OnChannelDiffLock(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool active = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([active](nismara::core::TelemetrySnapshot& s) {
        s.differential_lock = active;
    });
}

SCSAPI_VOID OnChannelFuelWarning(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool active = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([active](nismara::core::TelemetrySnapshot& s) {
        s.fuel_warning = active;
    });
}

SCSAPI_VOID OnChannelFuelAvgConsumption(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    // SCS fuel consumption is in liters per meter. Convert to L/100km: val * 100000.0f
    const float val = value->value_float.value;
    const float l_per_100km = (val > 0.0f) ? (val * 100000.0f) : 0.0f;
    nismara::core::TelemetryState::Instance().Write([l_per_100km](nismara::core::TelemetrySnapshot& s) {
        s.fuel_avg_consumption = l_per_100km;
    });
}

SCSAPI_VOID OnChannelSpeedLimit(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float limit_mps = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([limit_mps](nismara::core::TelemetrySnapshot& s) {
        s.speed_limit_kmh = std::fabs(limit_mps) * 3.6f;
    });
}

SCSAPI_VOID OnChannelOilTemp(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float temp_c = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([temp_c](nismara::core::TelemetrySnapshot& s) {
        s.oil_temperature_c = temp_c;
    });
}

SCSAPI_VOID OnChannelWaterTemp(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float temp_c = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([temp_c](nismara::core::TelemetrySnapshot& s) {
        s.water_temperature_c = temp_c;
    });
}

SCSAPI_VOID OnChannelBrakeAirPressure(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    // SCS brake air pressure is in psi (or bar depending on game config)
    const float psi = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([psi](nismara::core::TelemetrySnapshot& s) {
        s.brake_air_pressure_psi = psi;
    });
}

SCSAPI_VOID OnChannelBatteryVoltage(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float v = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([v](nismara::core::TelemetrySnapshot& s) {
        s.battery_voltage = v;
    });
}

static bool g_has_pos_baseline = false;
static double g_last_pos_x = 0.0;
static double g_last_pos_y = 0.0;
static double g_last_pos_z = 0.0;
static std::chrono::steady_clock::time_point g_last_pos_sample_time = std::chrono::steady_clock::now();

SCSAPI_VOID OnChannelWorldPlacement(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_dplacement) {
        return;
    }

    const scs_value_dplacement_t placement = value->value_dplacement;
    // SCS euler heading is normalized in rotations: <0.0, 1.0) counterclockwise from North
    float heading_deg = std::fmod(360.0f - (placement.orientation.heading * 360.0f), 360.0f);
    if (heading_deg < 0.0f) {
        heading_deg += 360.0f;
    }
    const float pitch_deg = placement.orientation.pitch * 360.0f;
    const float roll_deg = placement.orientation.roll * 360.0f;

    const auto now = std::chrono::steady_clock::now();

    nismara::core::TelemetryState::Instance().Write(
        [placement, heading_deg, pitch_deg, roll_deg, now](nismara::core::TelemetrySnapshot& s) {
            s.pos_x = placement.position.x;
            s.pos_y = placement.position.y;
            s.pos_z = placement.position.z;
            s.heading_deg = heading_deg;
            s.pitch_deg = pitch_deg;
            s.roll_deg = roll_deg;

            // Only track coordinate displacement while an active delivery is underway and not paused
            const bool has_active_delivery = s.job_active || !s.active_job_db_id.empty();
            if (!has_active_delivery || s.is_paused) {
                g_has_pos_baseline = false;
                return;
            }

            // If player took legitimate ferry or train, sync the destination baseline coordinates without violation
            if (s.hardcore_in_transit) {
                g_last_pos_x = placement.position.x;
                g_last_pos_y = placement.position.y;
                g_last_pos_z = placement.position.z;
                g_last_pos_sample_time = now;
                g_has_pos_baseline = true;
                return;
            }

            if (!g_has_pos_baseline) {
                g_last_pos_x = placement.position.x;
                g_last_pos_y = placement.position.y;
                g_last_pos_z = placement.position.z;
                g_last_pos_sample_time = now;
                g_has_pos_baseline = true;
                return;
            }

            const float dt_sec = std::chrono::duration<float>(now - g_last_pos_sample_time).count();
            if (dt_sec >= 1.0f) {
                const double dx = placement.position.x - g_last_pos_x;
                const double dz = placement.position.z - g_last_pos_z;
                const double dist_2d_m = std::sqrt(dx * dx + dz * dz);
                const float apparent_speed_kmh = static_cast<float>((dist_2d_m / dt_sec) * 3.6);

                // Anti-Teleport Check (Camera 0 / Freecam F9 / command goto):
                // Commercial semi-truck cannot physically exceed 360 km/h or jump > 300 meters in <= 1-2 seconds.
                // Any displacement exceeding 300 meters and 360 km/h outside transit is an undeniable teleportation.
                if (dist_2d_m > 300.0 && apparent_speed_kmh > 360.0f) {
                    s.hardcore_warp_detected = true;
                    if (!s.hardcore_disqualified) {
                        s.hardcore_disqualified = true;
                        s.hardcore_disqualify_reason = "Teleportasi posisi terdeteksi (Kamera 0/Relokasi tidak sah)";
                    }
                    LogToGame(
                        SCS_LOG_TYPE_warning,
                        "[NismaraTracker] Teleport detected! Jumped %.1f m in %.2f s (Speed: %.1f km/h)",
                        dist_2d_m,
                        dt_sec,
                        apparent_speed_kmh);
                }

                g_last_pos_x = placement.position.x;
                g_last_pos_y = placement.position.y;
                g_last_pos_z = placement.position.z;
                g_last_pos_sample_time = now;
            }

            // Perekaman Jejak Rute (Breadcrumb Polyline Sampler)
            if (has_active_delivery && !s.is_paused) {
                const double r_dx = placement.position.x - s.route_last_recorded_x;
                const double r_dz = placement.position.z - s.route_last_recorded_z;
                const double r_dist_m = std::sqrt(r_dx * r_dx + r_dz * r_dz);
                float h_diff = std::abs(heading_deg - s.route_last_recorded_heading);
                if (h_diff > 180.0f) h_diff = 360.0f - h_diff;

                if (!s.route_has_initial_point || r_dist_m >= 500.0 || (r_dist_m >= 150.0 && h_diff >= 20.0f)) {
                    nismara::core::RoutePoint pt;
                    pt.x = static_cast<int32_t>(std::round(placement.position.x));
                    pt.z = static_cast<int32_t>(std::round(placement.position.z));
                    pt.spd = static_cast<uint8_t>(std::clamp(static_cast<int>(s.speed_kmh), 0, 255));

                    // If only the initial stationary point (<= 2 km/h) exists and the truck
                    // has not driven yet (< 0.25 km), overwrite point #0 when the game
                    // spawns/relocates the truck to the pickup depot so no false jump line is recorded.
                    if (s.job_route_points.size() == 1 &&
                        s.job_route_points.front().spd <= 2 &&
                        pt.spd <= 2 &&
                        s.job_driven_distance_km < 0.25f) {
                        s.job_route_points[0] = pt;
                        if (!s.job_pending_route_points.empty()) {
                            s.job_pending_route_points.back() = pt;
                        } else {
                            s.job_pending_route_points.push_back(pt);
                        }
                    } else {
                        s.job_route_points.push_back(pt);
                        s.job_pending_route_points.push_back(pt);
                    }

                    s.route_last_recorded_x = placement.position.x;
                    s.route_last_recorded_z = placement.position.z;
                    s.route_last_recorded_heading = heading_deg;
                    s.route_has_initial_point = true;
                }
            }
        });
}

SCSAPI_VOID OnChannelWear(
    const scs_string_t name,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!name || !value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float wear = std::clamp(value->value_float.value, 0.0f, 1.0f);

    nismara::core::TelemetryState::Instance().Write([name, wear](nismara::core::TelemetrySnapshot& s) {
        if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_wear_cabin) == 0) {
            s.wear_cabin = wear;
            UpdateCumulativeWear(s, wear, s.job_prev_wear_cabin, s.job_accum_wear_cabin, 0);
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_wear_chassis) == 0) {
            s.wear_chassis = wear;
            UpdateCumulativeWear(s, wear, s.job_prev_wear_chassis, s.job_accum_wear_chassis, 0);
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_wear_wheels) == 0) {
            s.wear_wheels = wear;
            s.job_prev_wear_wheels = wear; // Tire wear is natural consumption, excluded from crash damage
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_wear_engine) == 0) {
            s.wear_engine = wear;
            UpdateCumulativeWear(s, wear, s.job_prev_wear_engine, s.job_accum_wear_engine, 0);
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_wear_transmission) == 0) {
            s.wear_transmission = wear;
            UpdateCumulativeWear(s, wear, s.job_prev_wear_transmission, s.job_accum_wear_transmission, 0);
        } else if (std::strcmp(name, SCS_TELEMETRY_JOB_CHANNEL_cargo_damage) == 0) {
            // Track cargo damage strictly from the single authoritative job.cargo.damage channel
            // to prevent multi-part trailer ping-pong (e.g. jeep dolly trailer.0 = 0% vs job = 1.8%).
            s.cargo_damage = wear;
            UpdateCumulativeWear(s, wear, s.job_prev_cargo_damage, s.job_accum_cargo_damage, 2);
        }

        if (s.job_active) {
            s.job_accum_vehicle_damage = std::max({
                s.job_accum_vehicle_damage,
                s.job_accum_wear_engine,
                s.job_accum_wear_transmission,
                s.job_accum_wear_cabin,
                s.job_accum_wear_chassis
            });
        }
    });
}

SCSAPI_VOID OnChannelTrailerWear(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t context) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const uintptr_t packed = reinterpret_cast<uintptr_t>(context);
    const size_t t_idx = static_cast<size_t>(packed >> 4);
    const uint32_t part = static_cast<uint32_t>(packed & 0xFu);
    if (t_idx >= nismara::core::kMaxTelemetryTrailers) {
        return;
    }

    const float wear = std::clamp(value->value_float.value, 0.0f, 1.0f);
    nismara::core::TelemetryState::Instance().Write([t_idx, part, wear](nismara::core::TelemetrySnapshot& s) {
        if (!s.trailer_unit_connected[t_idx]) {
            return; // Ignore unconnected trailer slots
        }
        if (part == 0u) {
            s.trailer_unit_wear_chassis[t_idx] = wear;
            UpdateCumulativeWear(
                s, wear, s.job_prev_trailer_chassis[t_idx], s.job_accum_trailer_chassis[t_idx], 1);
        } else if (part == 1u) {
            s.trailer_unit_wear_body[t_idx] = wear;
            UpdateCumulativeWear(
                s, wear, s.job_prev_trailer_body[t_idx], s.job_accum_trailer_body[t_idx], 1);
        } else if (part == 2u) {
            s.trailer_unit_wear_wheels[t_idx] = wear;
            s.job_prev_trailer_wheels[t_idx] = wear; // Trailer tire wear excluded from crash damage
        }

        RecomputeTrailerWearSummary(s);

        if (s.job_active) {
            s.job_accum_trailer_damage = std::max({
                s.job_accum_trailer_damage,
                s.job_accum_trailer_chassis[t_idx],
                s.job_accum_trailer_body[t_idx]
            });
        }
    });
}

SCSAPI_VOID OnChannelTrailerConnected(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t context) {
    if (!value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const size_t t_idx = static_cast<size_t>(reinterpret_cast<uintptr_t>(context));
    if (t_idx >= nismara::core::kMaxTelemetryTrailers) {
        return;
    }

    const bool connected = (value->value_bool.value != 0);
    bool any_connected = false;
    nismara::core::TelemetryState::Instance().Write([t_idx, connected, &any_connected](nismara::core::TelemetrySnapshot& s) {
        const bool newly_connected = connected && !s.trailer_unit_connected[t_idx];
        s.trailer_unit_connected[t_idx] = connected;
        if (!connected) {
            s.trailer_unit_wear_chassis[t_idx] = 0.0f;
            s.trailer_unit_wear_body[t_idx] = 0.0f;
            s.trailer_unit_wear_wheels[t_idx] = 0.0f;
            // Use sentinel (-1) so re-coupling a pre-worn owned trailer seeds baseline instead of logging fake damage
            s.job_prev_trailer_chassis[t_idx] = -1.0f;
            s.job_prev_trailer_body[t_idx] = -1.0f;
            s.job_prev_trailer_wheels[t_idx] = -1.0f;
        } else if (newly_connected) {
            // Re-arm sentinel on newly coupled trailer unit (owned multi-trailer or External Contract spawn)
            s.job_prev_trailer_chassis[t_idx] = -1.0f;
            s.job_prev_trailer_body[t_idx] = -1.0f;
            s.job_prev_trailer_wheels[t_idx] = -1.0f;
            ArmWearBaselineGraceWindow(3);
        }

        for (bool unit_conn : s.trailer_unit_connected) {
            if (unit_conn) {
                any_connected = true;
                break;
            }
        }
        s.trailer_connected = any_connected;
        RecomputeTrailerWearSummary(s);
    });

    // If a Freight Market / External Contracts job (or resumed mid-trip save) was waiting
    // for the trailer to couple and cargo is loaded, activate job tracking now!
    // Check whenever `any_connected == true` (not only on false->true transitions) so saves loaded
    // with an already-coupled trailer immediately promote pending jobs on the first frame.
    if (any_connected) {
        PendingJobContract ready_job{};
        {
            std::lock_guard<std::mutex> lock(g_pending_job_mutex);
            if (g_pending_job.active && g_pending_job.cargo_loaded) {
                ready_job = g_pending_job;
                g_pending_job = PendingJobContract{};
            }
        }
        if (ready_job.active) {
            nismara::core::Logger::Instance().Info(
                "JOB",
                "Trailer coupled -> promoting pending " + ready_job.market + " job (" +
                    ready_job.src_city + " -> " + ready_job.dst_city + ")");
            ActivateJobContract(ready_job);
        }
    }
}

SCSAPI_VOID OnChannelGameTime(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_u32) {
        return;
    }
    const uint32_t game_time = value->value_u32.value;
    static auto last_time_sample = std::chrono::steady_clock::now();
    static int consecutive_warp_ticks = 0;
    const auto now = std::chrono::steady_clock::now();
    const float dt_wall = std::chrono::duration<float>(now - last_time_sample).count();
    last_time_sample = now;

    bool newly_warped = false;
    float warp_ratio_snap = 0.0f;

    nismara::core::TelemetryState::Instance().Write([game_time, dt_wall, &newly_warped, &warp_ratio_snap](nismara::core::TelemetrySnapshot& s) {
        if (s.job_active && dt_wall >= 1.0f && s.game_time_minutes > 0 && game_time > s.game_time_minutes && !s.is_paused) {
            const uint32_t delta_minutes = game_time - s.game_time_minutes;

            // 1. Abaikan langsung aktivitas resmi game: Feri, Kereta, atau Tidur (lompatan >= 10 menit)
            // Tidak bergantung pada kecepatan loading HDD/SSD maupun timer detik dunia nyata
            if (s.hardcore_in_transit || delta_minutes >= 10) {
                consecutive_warp_ticks = 0;
                s.hardcore_in_transit = false;
                s.game_time_minutes = game_time;
                g_has_pos_baseline = false;
                return;
            }

            // 2. Deteksi cheat 'warp' berkelanjutan (speedhack di mana waktu game dipercepat secara kontinu)
            const float dt_game_sec = static_cast<float>(delta_minutes) * 60.0f;
            const float time_ratio = dt_game_sec / dt_wall;

            if (time_ratio > 26.0f) {
                consecutive_warp_ticks++;
                if (consecutive_warp_ticks >= 3) {
                    if (!s.hardcore_warp_detected) {
                        newly_warped = true;
                        warp_ratio_snap = time_ratio;
                    }
                    s.hardcore_warp_detected = true;
                    if (!s.hardcore_disqualified) {
                        s.hardcore_disqualified = true;
                        s.hardcore_disqualify_reason = "Manipulasi waktu permainan (Warp/Speedhack terdeteksi)";
                    }
                }
            } else {
                consecutive_warp_ticks = 0;
            }
        }
        s.game_time_minutes = game_time;
    });

    if (newly_warped) {
        nismara::core::Logger::Instance().Warn(
            "ANTICHEAT",
            "Time warp/speedhack detected (time_ratio=" + std::to_string(static_cast<int>(warp_ratio_snap)) + "x); Hardcore disqualified");
    }
}

SCSAPI_VOID OnChannelNextRestStop(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_s32) {
        return;
    }
    const int32_t rest_min = value->value_s32.value;
    nismara::core::TelemetryState::Instance().Write([rest_min](nismara::core::TelemetrySnapshot& s) {
        s.next_rest_stop_minutes = rest_min;
        if (s.job_active && rest_min < 0) {
            const int32_t overdue = -rest_min;
            if (overdue > 30) {
                s.hardcore_rest_overdue_minutes = std::max(s.hardcore_rest_overdue_minutes, overdue);
            }
        }
    });
}

SCSAPI_VOID OnChannelNavigationDistance(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float nav_dist_m = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([nav_dist_m](nismara::core::TelemetrySnapshot& s) {
        s.navigation_distance_m = std::max(0.0f, nav_dist_m);
    });
}

SCSAPI_VOID OnChannelNavigationTime(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float nav_time_sec = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([nav_time_sec](nismara::core::TelemetrySnapshot& s) {
        s.navigation_time_sec = std::max(0.0f, nav_time_sec);
    });
}

SCSAPI_VOID OnChannelHudBoolIndicator(
    const scs_string_t name,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!name || !value || value->type != SCS_VALUE_TYPE_bool) {
        return;
    }
    const bool on = (value->value_bool.value != 0);
    nismara::core::TelemetryState::Instance().Write([name, on](nismara::core::TelemetrySnapshot& s) {
        if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_light_low_beam) == 0) {
            s.light_low_beam = on;
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_light_lblinker) == 0) {
            s.light_lblinker = on;
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_light_rblinker) == 0) {
            s.light_rblinker = on;
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_light_beacon) == 0) {
            s.light_beacon = on;
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_lift_axle_indicator) == 0) {
            s.truck_lift_axle = on;
        } else if (std::strcmp(name, SCS_TELEMETRY_TRUCK_CHANNEL_trailer_lift_axle_indicator) == 0) {
            s.trailer_lift_axle = on;
        }
    });
}

SCSAPI_VOID OnChannelLocalScale(
    const scs_string_t /*name*/,
    const scs_u32_t /*index*/,
    const scs_value_t* const value,
    const scs_context_t /*context*/) {
    if (!value || value->type != SCS_VALUE_TYPE_float) {
        return;
    }
    const float scale = value->value_float.value;
    nismara::core::TelemetryState::Instance().Write([scale](nismara::core::TelemetrySnapshot& s) {
        s.local_scale = scale;
    });
}

// ============================================================================
// Telemetry Event Callbacks
// ============================================================================

SCSAPI_VOID OnTelemetryFrameStart(
    const scs_event_t event,
    const void* const event_info,
    const scs_context_t /*context*/) {
    if (event != SCS_TELEMETRY_EVENT_frame_start || !event_info) {
        return;
    }
    const auto* frame = static_cast<const scs_telemetry_frame_start_t*>(event_info);

    static scs_timestamp_t last_sim_time = 0;
    static auto last_advance_tp = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();

    bool sim_advanced = false;
    if (frame->paused_simulation_time != 0 && frame->paused_simulation_time != last_sim_time) {
        last_sim_time = frame->paused_simulation_time;
        last_advance_tp = now;
        sim_advanced = true;
    } else {
        const float elapsed_sec = std::chrono::duration<float>(now - last_advance_tp).count();
        if (elapsed_sec < 0.25f && last_sim_time != 0) {
            sim_advanced = true;
        }
    }

    // Periodic Hardcore profile / mod check every 2 seconds:
    // - While idle / menu / free roam: keeps UI status live immediately after user adjusts settings or reloads profile.
    // - While on an active job: detects mid-trip tampering (Options menu config_local.cfg OR Developer Console game.log.txt)
    //   and permanently latches hardcore_disqualified = true even if reverted before delivery.
    static auto last_cvar_check_time = std::chrono::steady_clock::now();
    const float cvar_dt = std::chrono::duration<float>(now - last_cvar_check_time).count();
    if (cvar_dt >= 2.0f) {
        last_cvar_check_time = now;
        if (nismara::core::IsCompanionAppRunning()) {
            try {
                // Live hot-reload of Companion UI preferences (keybinds, wallpapers, Discord RPC, Cabin HUD)
                nismara::core::ConfigManager::Instance().ReloadIfModified();
                nismara::ui::CabinHud::Instance().ReloadIfModified();

            const auto game_docs = nismara::core::ConfigManager::Instance().GetGameUserDataDirectory();
            static uint64_t last_watched_sig = 0;
            const uint64_t cur_sig = nismara::core::ProfileValidator::GetWatchedConfigSignature(game_docs);
            if (cur_sig != 0 && cur_sig != last_watched_sig) {
                last_watched_sig = cur_sig;
                const auto hc_status = nismara::core::ProfileValidator::ScanProfileSettings(game_docs);
                bool midtrip_tampered = false;
                std::string midtrip_reason;
                bool active_no_trailer = false;
                nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
                    s.hardcore_profile_scanned = hc_status.scanned;
                    s.hc_traffic_ok = hc_status.traffic_ok;
                    s.hc_fatigue_ok = hc_status.fatigue_ok;
                    s.hc_police_ok = hc_status.police_ok;
                    s.hc_parking_ok = hc_status.parking_ok;
                    s.hc_road_events_ok = hc_status.road_events_ok;
                    s.hc_rain_prob_ok = hc_status.rain_prob_ok;
                    s.hc_advanced_coupling_ok = hc_status.advanced_coupling_ok;
                    s.hc_fuel_simulation_ok = hc_status.fuel_simulation_ok;
                    s.hc_air_brake_ok = hc_status.air_brake_ok;
                    s.hc_forbidden_mods_found = hc_status.has_forbidden_mods;
                    s.hc_forbidden_mods_list.clear();
                    if (hc_status.has_forbidden_mods && !hc_status.forbidden_mods.empty()) {
                        for (size_t i = 0; i < hc_status.forbidden_mods.size(); ++i) {
                            if (i > 0) s.hc_forbidden_mods_list += ", ";
                            s.hc_forbidden_mods_list += hc_status.forbidden_mods[i];
                        }
                    }

                    s.is_map_mod = !hc_status.detected_map_id.empty();
                    s.active_map_id = hc_status.detected_map_id;
                    s.active_map_name = hc_status.detected_map_name;

                    active_no_trailer = (s.job_category == "coach" || s.job_category == "car");
                    if (s.job_active && !s.hardcore_disqualified &&
                        !AreHardcoreSettingsValid(hc_status, active_no_trailer)) {
                        s.hardcore_disqualified = true;
                        s.hardcore_disqualify_reason = "Pengaturan diubah saat rute: " + hc_status.GetSummaryReason(active_no_trailer);
                        midtrip_tampered = true;
                        midtrip_reason = s.hardcore_disqualify_reason;
                    }
                });

                const std::string cur_summary = hc_status.GetSummaryReason(active_no_trailer) +
                    "|" + (hc_status.active_config_local_path.empty() ? "none" : hc_status.active_config_local_path);
                if (midtrip_tampered) {
                    g_last_logged_hc_summary = cur_summary;
                    nismara::core::Logger::Instance().Warn(
                        "HARDCORE",
                        "Mid-trip setting tamper latched! " + midtrip_reason +
                            " | profile_cfg=" + (hc_status.active_config_local_path.empty() ? "none" : hc_status.active_config_local_path));
                } else if (cur_summary != g_last_logged_hc_summary) {
                    g_last_logged_hc_summary = cur_summary;
                    nismara::core::Logger::Instance().Info(
                        "HARDCORE",
                        "Config change re-scan: " + hc_status.GetSummaryReason(active_no_trailer) +
                            " | profile_cfg=" + (hc_status.active_config_local_path.empty() ? "none" : hc_status.active_config_local_path));
                }
                }
            } catch (...) {}
        }
    }

    nismara::core::TelemetryState::Instance().Write([sim_advanced](nismara::core::TelemetrySnapshot& s) {
        // Driver is strictly in-world driving only if:
        // 1. Simulation clock is ticking (not paused, not in loading screen)
        // 2. Pause event is false
        // 3. Truck model is actively loaded
        // 4. In-game world time is running (> 0)
        // 5. Position in the world map is valid (not in main menu showroom)
        const bool in_world = sim_advanced &&
                              !s.is_paused &&
                              !s.truck_in_game_id.empty() &&
                              s.game_time_minutes > 0 &&
                              (std::abs(s.pos_x) > 1.0 || std::abs(s.pos_z) > 1.0);

        if (s.is_driving_in_world != in_world) {
            s.is_driving_in_world = in_world;
            if (in_world && s.job_active && s.job_driven_distance_km < 0.05f) {
                ArmWearBaselineGraceWindow(3);
            }
            if (!in_world && nismara::ui::TabletGui::Instance().IsVisible()) {
                nismara::ui::TabletGui::Instance().SetVisible(false);
                nismara::hooks::Dx11Hook::Instance().OnOverlayVisibilityChanged(false);
            }
        }
    });

    // Flush debounced collision incident (1.5s window) and immediately lock damage to local vault
    if (FlushPendingCollisionIfReady(false)) {
        SaveLocalVaultCheckpointNow("Insiden Tercatat Lokal");
    }

    // Periodic Local-First Vault Checkpoint (~1ms atomic disk write, 0 server/Redis load)
    static auto last_checkpoint_time = std::chrono::steady_clock::now();
    static bool prev_hc_disq_latched = false;
    const float cp_dt = std::chrono::duration<float>(now - last_checkpoint_time).count();
    const auto snap_for_cp = nismara::core::TelemetryState::Instance().GetSnapshot();
    const bool has_delivery = snap_for_cp.job_active && nismara::core::LocalJobVault::Instance().HasActiveJob();

    if (has_delivery) {
        const bool hc_newly_disqualified = snap_for_cp.hardcore_disqualified && !prev_hc_disq_latched;
        prev_hc_disq_latched = snap_for_cp.hardcore_disqualified;

        const bool is_stopped = (snap_for_cp.speed_kmh < 0.5f) &&
                                (snap_for_cp.parking_brake || !snap_for_cp.engine_running || snap_for_cp.is_paused);
        const float dist_since_last_cp = snap_for_cp.job_driven_distance_km - snap_for_cp.last_checkpoint_driven_distance_km;

        const bool trigger_stopped = is_stopped && (cp_dt >= 30.0f) && (dist_since_last_cp >= 0.2f);
        const bool trigger_autosave = (cp_dt >= 60.0f) && (dist_since_last_cp >= 0.5f);

        if (hc_newly_disqualified || trigger_stopped || trigger_autosave) {
            last_checkpoint_time = now;
            SaveLocalVaultCheckpointNow("Tersimpan Lokal");
        }

        // Hybrid Cloud Snapshot (Opsi A): every 15 minutes (min delta 5 km) hand off
        // ~1 KB metadata + draft route to Nismara Companion for Warnet / Multi-PC durability.
        const int64_t now_unix_sec = static_cast<int64_t>(std::time(nullptr));
        const int64_t since_cloud_snap_sec =
            (snap_for_cp.last_cloud_snapshot_unix_sec > 0)
                ? (now_unix_sec - snap_for_cp.last_cloud_snapshot_unix_sec)
                : 0;
        const float dist_since_cloud_snap =
            snap_for_cp.job_driven_distance_km - snap_for_cp.last_cloud_snapshot_driven_km;
        if (!snap_for_cp.active_job_db_id.empty() &&
            since_cloud_snap_sec >= 900 &&
            dist_since_cloud_snap >= 5.0f) {
            SaveCloudSnapshotHandoffNow("Snapshot Cloud Tersimpan");
        }
    } else {
        prev_hc_disq_latched = false;
    }

    // Radio lifecycle: auto-connect when the driver is inside the truck cabin,
    // disconnect after leaving it. 10s hysteresis avoids churn while paused or
    // in menus, and the Companion watchdog covers a hard game exit.
    {
        static bool radio_connected_intent = false;
        static std::chrono::steady_clock::time_point last_cabin_seen{};
        const auto now_radio = std::chrono::steady_clock::now();
        const bool raw_in_cabin = nismara::core::TelemetryState::Instance().IsInCabinDrivingSession();
        if (raw_in_cabin) {
            last_cabin_seen = now_radio;
        }
        const bool stable_in_cabin =
            raw_in_cabin ||
            (radio_connected_intent &&
             (now_radio - last_cabin_seen) < std::chrono::seconds(10));
        if (stable_in_cabin != radio_connected_intent) {
            radio_connected_intent = stable_in_cabin;
            nismara::core::RadioLink::Instance().SetRunning(stable_in_cabin);
            if (!stable_in_cabin) {
                nismara::core::RadioLink::Instance().SetKeyboardPtt(false);
                nismara::core::RadioLink::Instance().SetControllerPtt(false);
            }
        }
    }

    // Auto-Reconnect Outbox Drain (every 30 seconds when pending offline jobs exist)
    static auto last_outbox_retry_time = std::chrono::steady_clock::now();
    const float outbox_dt = std::chrono::duration<float>(now - last_outbox_retry_time).count();
    if (outbox_dt >= 30.0f) {
        last_outbox_retry_time = now;
        if (snap_for_cp.pending_offline_jobs_count > 0 && nismara::core::IsCompanionAppRunning()) {
            nismara::core::ApiClient::Instance().FlushPendingOutboxAsync();
        }
    }

    if (snap_for_cp.checkpoint_status_timer > 0.0f) {
        nismara::core::TelemetryState::Instance().Write([](nismara::core::TelemetrySnapshot& s) {
            if (s.checkpoint_status_timer > 0.0f) {
                s.checkpoint_status_timer -= 0.05f;
                if (s.checkpoint_status_timer <= 0.0f) {
                    s.checkpoint_status = "None";
                }
            }
        });
    }
}

SCSAPI_VOID OnTelemetryPause(
    const scs_event_t event,
    const void* const /*event_info*/,
    const scs_context_t /*context*/) {
    const bool paused = (event == SCS_TELEMETRY_EVENT_paused);
    nismara::core::TelemetryState::Instance().Write([paused](nismara::core::TelemetrySnapshot& s) {
        s.is_paused = paused;
        if (paused) {
            s.is_driving_in_world = false;
        }
    });

    if (paused) {
        if (nismara::ui::TabletGui::Instance().IsVisible()) {
            nismara::ui::TabletGui::Instance().SetVisible(false);
            nismara::hooks::Dx11Hook::Instance().OnOverlayVisibilityChanged(false);
        }
    }
}

void ActivateJobContract(const PendingJobContract& job) {
    bool should_post_start = false;
    nismara::core::JobStartRequest start_req{};

    const auto acc = nismara::core::TelemetryState::Instance().GetDriverAccount();
    std::string matched_fleet_number;
    if (acc.active_fleet_index >= 0 && acc.active_fleet_index < static_cast<int>(acc.fleets.size())) {
        matched_fleet_number = acc.fleets[acc.active_fleet_index].fleet_number;
    }

    nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
        const std::string expected_cat = job.is_car_job ? "car" : "truck";
        const bool is_new_contract =
            !s.job_active ||
            s.job_category != expected_cat ||
            s.cargo_id != job.cargo_id ||
            s.origin_city != job.src_city ||
            s.destination_city != job.dst_city;

        s.job_active = true;
        s.job_category = expected_cat;
        s.coach_route_fingerprint.clear();
        s.coach_stops.clear();
        s.coach_stages_count = 0;
        s.coach_current_stage = 0;
        s.coach_total_passengers = 0;
        s.cargo_id = job.cargo_id;
        s.cargo_name = job.cargo;
        s.cargo_mass_kg = job.mass;
        s.origin_city = job.src_city;
        s.origin_company = job.src_comp;
        s.origin_company_id = job.src_comp_id;
        s.destination_city = job.dst_city;
        s.destination_company = job.dst_comp;
        s.destination_company_id = job.dst_comp_id;
        s.contract_deadline_min = job.deadline;
        s.reward_payout = job.income;
        s.planned_distance_km = job.planned_km;
        s.job_market = job.market;
        s.is_special_job = job.special_job;
        s.last_job_status = job.is_car_job ? "Active Road Trip (car_job)" : "Active Contract (job_started)";

        if (is_new_contract) {
            g_has_pos_baseline = false;
            ResetPendingCollision();
            s.job_start_odometer_km = s.odometer_km;
            s.job_session_start_odometer_km = s.odometer_km;
            s.job_last_odometer_km = (s.odometer_km > 0.0f) ? s.odometer_km : -1.0f;
            s.job_resumed_driven_distance_km = 0.0f;
            s.job_driven_distance_km = 0.0f;
            s.job_start_timestamp_sec = static_cast<int64_t>(std::time(nullptr));
            s.job_last_fuel_liters = s.fuel_current;
            s.job_fuel_consumed_liters = 0.0f;
            s.job_max_speed_kmh = s.speed_kmh;
            s.job_fines.clear();
            s.job_incidents.clear();
            s.active_job_db_id.clear();
            s.active_client_job_uuid.clear();
            s.company_rep_available = false;
            s.company_rep_score = 0.0;
            s.company_rep_tier = 1;
            s.company_rep_tier_label.clear();
            s.company_rep_bonus_pct = 0.0;
            s.company_rep_source_name.clear();
            s.company_rep_source_score = 0.0;
            s.company_rep_dest_name.clear();
            s.company_rep_dest_score = 0.0;

            // Hardcore tracking reset
            s.hardcore_speeding_seconds = 0.0f;
            s.hardcore_rest_overdue_minutes = 0;
            s.hardcore_auto_park_used = false;
            s.hardcore_warp_detected = false;
            ResetSpeedAndComfortCounters(s);

            // Fresh Hardcore profile & forbidden mod scan at job start (only when Companion is running)
            if (nismara::core::IsCompanionAppRunning()) {
                try {
                    const auto game_docs = nismara::core::ConfigManager::Instance().GetGameUserDataDirectory();
                    const auto hc_status = nismara::core::ProfileValidator::ScanProfileSettings(game_docs);
                    s.hardcore_profile_scanned = true;
                    s.hc_traffic_ok = hc_status.traffic_ok;
                    s.hc_fatigue_ok = hc_status.fatigue_ok;
                    s.hc_police_ok = hc_status.police_ok;
                    s.hc_parking_ok = hc_status.parking_ok;
                    s.hc_road_events_ok = hc_status.road_events_ok;
                    s.hc_rain_prob_ok = hc_status.rain_prob_ok;
                    s.hc_advanced_coupling_ok = hc_status.advanced_coupling_ok;
                    s.hc_fuel_simulation_ok = hc_status.fuel_simulation_ok;
                    s.hc_air_brake_ok = hc_status.air_brake_ok;
                    s.hc_forbidden_mods_found = hc_status.has_forbidden_mods;
                    s.hc_forbidden_mods_list.clear();
                    if (hc_status.has_forbidden_mods && !hc_status.forbidden_mods.empty()) {
                        for (size_t i = 0; i < hc_status.forbidden_mods.size(); ++i) {
                            if (i > 0) s.hc_forbidden_mods_list += ", ";
                            s.hc_forbidden_mods_list += hc_status.forbidden_mods[i];
                        }
                    }

                    const bool hc_valid_at_start = AreHardcoreSettingsValid(hc_status, job.is_car_job);
                    s.hardcore_eligible_at_start = hc_valid_at_start;
                    s.hardcore_disqualified = !hc_valid_at_start;
                    if (!hc_valid_at_start) {
                        s.hardcore_disqualify_reason = hc_status.GetSummaryReason(job.is_car_job);
                    } else {
                        s.hardcore_disqualify_reason.clear();
                    }
                } catch (...) {}
            }

            // Initialize cumulative damage baselines to sentinel (-1.0f) so the first live
            // driving frame seeds the vehicle/trailer's true pre-existing wear cleanly
            // (never miscounting pre-existing wear from previous jobs or External Contract loads as new crash damage).
            s.job_prev_wear_engine = -1.0f;
            s.job_prev_wear_transmission = -1.0f;
            s.job_prev_wear_cabin = -1.0f;
            s.job_prev_wear_chassis = -1.0f;
            s.job_prev_wear_wheels = -1.0f;
            ResetTrailerWearBaselines(s);
            s.job_prev_cargo_damage = -1.0f;
            ArmWearBaselineGraceWindow(3);

            s.job_accum_wear_engine = 0.0f;
            s.job_accum_wear_transmission = 0.0f;
            s.job_accum_wear_cabin = 0.0f;
            s.job_accum_wear_chassis = 0.0f;
            s.job_accum_wear_wheels = 0.0f;
            ResetTrailerWearAccumulators(s, 0.0f);
            s.job_accum_vehicle_damage = 0.0f;
            s.job_accum_cargo_damage = 0.0f;

            should_post_start = true;
            start_req.game_id = (s.game_id == "ats" || s.game_id == "amtrucks") ? "2" : "1";
            start_req.game_mode = MapServerModeToGameMode(s.server_mode);
            start_req.market_type = job.market;
            start_req.job_category = s.job_category;
            start_req.source_city = job.src_city;
            start_req.destination_city = job.dst_city;
            start_req.source_company = job.src_comp;
            start_req.source_company_id = job.src_comp_id;
            start_req.destination_company = job.dst_comp;
            start_req.destination_company_id = job.dst_comp_id;
            start_req.cargo_id = job.cargo_id;
            start_req.cargo_name = job.cargo;
            start_req.cargo_mass_tons = job.mass / 1000.0f;
            start_req.planned_distance_km = job.planned_km;
            start_req.vehicle_brand = s.truck_brand;
            start_req.vehicle_model = s.truck_name;
            start_req.vehicle_in_game_id = s.truck_in_game_id;
            start_req.fleet_number = matched_fleet_number;

            // Pass initial hardcore settings and forbidden mod scan to server
            start_req.has_forbidden_mods = s.hc_forbidden_mods_found;
            start_req.forbidden_mods_summary = s.hc_forbidden_mods_list;
            start_req.hc_traffic_ok = s.hc_traffic_ok;
            start_req.hc_fatigue_ok = s.hc_fatigue_ok;
            start_req.hc_police_ok = s.hc_police_ok;
            start_req.hc_parking_ok = s.hc_parking_ok;
            start_req.hc_road_events_ok = s.hc_road_events_ok;
            start_req.hc_rain_prob_ok = s.hc_rain_prob_ok;
            start_req.hc_advanced_coupling_ok = s.hc_advanced_coupling_ok;
            start_req.hc_fuel_simulation_ok = s.hc_fuel_simulation_ok;
            start_req.hc_air_brake_ok = s.hc_air_brake_ok;
        }
    });

    if (should_post_start) {
        const bool companion_ok = nismara::core::IsCompanionAppRunning();
        if (!companion_ok) {
            nismara::core::Logger::Instance().Warn("GATEKEEPER", "Skipped job tracking: Nismara Companion is not running");
        } else {
            const auto cfg = nismara::core::ConfigManager::Instance().GetConfig();
            const auto snap_now = nismara::core::TelemetryState::Instance().GetSnapshot();
            nismara::core::LocalVaultResumeData resumed_vault{};
            if (!cfg.driver_token.empty() &&
                nismara::core::LocalJobVault::Instance().TryResumeActiveJob(snap_now, cfg.driver_token, resumed_vault)) {
                nismara::core::TelemetryState::Instance().Write([&resumed_vault](nismara::core::TelemetrySnapshot& s) {
                    ApplyLocalVaultResumeToSnapshot(s, resumed_vault);
                });
                start_req.client_job_uuid = resumed_vault.client_job_uuid;
                nismara::core::Logger::Instance().Info(
                    "JOB",
                    "Resumed " + start_req.job_category + " job from local vault (uuid=" + resumed_vault.client_job_uuid +
                        ", route=" + job.src_city + " -> " + job.dst_city + ", fleet=" +
                        (matched_fleet_number.empty() ? "SEWA" : matched_fleet_number) + ")");
                if (resumed_vault.server_job_id.empty()) {
                    nismara::core::ApiClient::Instance().PostJobStartAsync(start_req);
                }
            } else if (!cfg.driver_token.empty() &&
                       TryMatchCloudOngoingJob(snap_now, snap_now.cloud_ongoing_job) &&
                       nismara::core::LocalJobVault::Instance().BeginJobFromCloudResume(
                           snap_now,
                           snap_now.cloud_ongoing_job,
                           cfg.driver_token,
                           matched_fleet_number,
                           start_req.game_mode,
                           resumed_vault)) {
                nismara::core::TelemetryState::Instance().Write([&resumed_vault](nismara::core::TelemetrySnapshot& s) {
                    ApplyLocalVaultResumeToSnapshot(s, resumed_vault);
                });
                nismara::core::Logger::Instance().Info(
                    "JOB",
                    "Cloud-resumed " + start_req.job_category + " job #" + resumed_vault.server_job_id +
                        " from previous PC/session (driven=" +
                        std::to_string(static_cast<int>(resumed_vault.driven_distance_km)) +
                        " km, route=" + job.src_city + " -> " + job.dst_city + ", draftRoute=" +
                        (resumed_vault.draft_route_url.empty() ? "none" : "yes") + ")");
            } else {
                const std::string new_uuid = nismara::core::LocalJobVault::Instance().BeginJob(
                    snap_now, cfg.driver_token, matched_fleet_number, start_req.game_mode);
                start_req.client_job_uuid = new_uuid;
                const int64_t init_snap_sec = static_cast<int64_t>(std::time(nullptr));
                nismara::core::TelemetryState::Instance().Write([&new_uuid, init_snap_sec](nismara::core::TelemetrySnapshot& s) {
                    s.active_client_job_uuid = new_uuid;
                    s.active_job_resumed_from_cloud = false;
                    s.active_job_draft_route_url.clear();
                    s.last_cloud_snapshot_driven_km = 0.0f;
                    s.last_cloud_snapshot_unix_sec = init_snap_sec;
                });
                nismara::core::Logger::Instance().Info(
                    "JOB",
                    "Started " + start_req.job_category + " job (uuid=" + new_uuid +
                        ", route=" + job.src_city + " -> " + job.dst_city + ", planned=" + std::to_string(job.planned_km) +
                        " km, mode=" + start_req.game_mode + ", fleet=" +
                        (matched_fleet_number.empty() ? "SEWA" : matched_fleet_number) +
                        ", hcStart=" + (snap_now.hardcore_eligible_at_start ? "OK" : ("NO: " + snap_now.hardcore_disqualify_reason)) + ")");
                if (cfg.driver_token.empty()) {
                    nismara::core::Logger::Instance().Warn("GATEKEEPER", "Skipped /jobs/start: driver_token is empty (not logged in)");
                } else {
                    nismara::core::ApiClient::Instance().PostJobStartAsync(start_req);
                }
            }
        }
    }

    if (nismara::core::IsCompanionAppRunning()) {
        LogToGame(SCS_LOG_TYPE_message, "[NismaraTracker] Active job loaded: %s (%s -> %s)",
                  job.cargo.c_str(), job.src_city.c_str(), job.dst_city.c_str());
    }
}

SCSAPI_VOID OnTelemetryConfiguration(
    const scs_event_t /*event*/,
    const void* const event_info,
    const scs_context_t /*context*/) {
    if (!event_info) {
        return;
    }

    try {
        const auto* info = static_cast<const scs_telemetry_configuration_t*>(event_info);
        if (!info->id) {
            return;
        }

        if (std::strcmp(info->id, SCS_TELEMETRY_CONFIG_truck) == 0) {
        const std::string brand_id = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_brand_id);
        const std::string model_id = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_id);
        const std::string brand = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_brand);
        const std::string name = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_name);
        const std::string plate = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_license_plate);
        const uint32_t wheels = GetU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_wheel_count, 4);
        const float fuel_cap = GetFloatAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_fuel_capacity, 0.0f);
        const float rpm_lim = GetFloatAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_rpm_limit, 2500.0f);

        // Do not overwrite existing truck data with empty strings from menu showroom
        if (model_id.empty() && brand.empty() && name.empty()) {
            return;
        }

        std::string canonical_in_game_id;
        if (!model_id.empty()) {
            if (model_id.rfind("vehicle.", 0) == 0) {
                canonical_in_game_id = model_id;
            } else if (!brand_id.empty() && model_id.rfind(brand_id + ".", 0) == 0) {
                canonical_in_game_id = "vehicle." + model_id;
            } else if (!brand_id.empty()) {
                canonical_in_game_id = "vehicle." + brand_id + "." + model_id;
            } else {
                canonical_in_game_id = model_id;
            }
        }

        // Some custom multiplayer mods (e.g. HaulMP Vans) leave `truck.brand` empty.
        // Derive a clean human-readable brand so receipts and RPC never show "Unknown Large".
        std::string effective_brand = brand;
        if (effective_brand.empty()) {
            if (canonical_in_game_id.rfind("vehicle.hmpvans.", 0) == 0 ||
                brand_id == "hmpvans" ||
                model_id.find("hmpvans") != std::string::npos) {
                effective_brand = "HaulMP Van";
            } else if (!brand_id.empty()) {
                effective_brand = brand_id;
                bool cap_next = true;
                for (char& ch : effective_brand) {
                    if (ch == '_' || ch == '.' || ch == '-') {
                        ch = ' ';
                        cap_next = true;
                    } else if (cap_next) {
                        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                        cap_next = false;
                    }
                }
            }
        }

        bool should_update_vault_vehicle = false;
        nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
            const bool vehicle_changed = !s.truck_in_game_id.empty() &&
                                         !canonical_in_game_id.empty() &&
                                         (s.truck_in_game_id != canonical_in_game_id);
            should_update_vault_vehicle =
                s.job_active &&
                (vehicle_changed || s.truck_brand != effective_brand || s.truck_name != name);

            s.truck_brand_id = brand_id;
            s.truck_model_id = model_id;
            s.truck_in_game_id = canonical_in_game_id;
            s.truck_brand = effective_brand;
            s.truck_name = name;
            s.license_plate = plate;
            s.truck_wheel_count = wheels;
            s.fuel_capacity = fuel_cap;
            s.engine_rpm_limit = (rpm_lim > 100.0f) ? rpm_lim : 2500.0f;

            // Reset odometer, fuel, and wear baselines on vehicle swap (e.g. Quick Job / HaulMP Courier Van)
            // so the new vehicle's existing odometer/wear never leaks into active job distance or crash damage.
            if (vehicle_changed) {
                s.job_last_odometer_km = -1.0f;
                s.job_last_fuel_liters = 0.0f;
                s.job_prev_wear_engine = -1.0f;
                s.job_prev_wear_transmission = -1.0f;
                s.job_prev_wear_cabin = -1.0f;
                s.job_prev_wear_chassis = -1.0f;
                s.job_prev_wear_wheels = -1.0f;
                ArmWearBaselineGraceWindow(3);
                g_has_pos_baseline = false;
            }
        });

        nismara::core::TelemetryState::Instance().MatchActiveFleet();

        const auto acc_check = nismara::core::TelemetryState::Instance().GetDriverAccount();
        const auto cfg_check = nismara::core::ConfigManager::Instance().GetConfig();
        const bool companion_ok = nismara::core::IsCompanionAppRunning();
        if (companion_ok && should_update_vault_vehicle && nismara::core::LocalJobVault::Instance().HasActiveJob()) {
            std::string matched_fleet_num;
            if (acc_check.active_fleet_index >= 0 &&
                acc_check.active_fleet_index < static_cast<int>(acc_check.fleets.size())) {
                matched_fleet_num = acc_check.fleets[acc_check.active_fleet_index].fleet_number;
            }
            nismara::core::LocalJobVault::Instance().UpdateActiveVehicle(
                effective_brand,
                name,
                canonical_in_game_id,
                matched_fleet_num,
                cfg_check.driver_token);
        }

        if (companion_ok && acc_check.fleets.empty() && !cfg_check.driver_token.empty()) {
            nismara::core::ApiClient::Instance().SyncAccountAsync();
        }

        if (companion_ok) {
            LogToGame(
                SCS_LOG_TYPE_message,
                "[NismaraTracker] Truck config loaded: %s %s (in_game_id=%s)",
                effective_brand.c_str(),
                name.c_str(),
                canonical_in_game_id.c_str());
        }
    } else if (std::strcmp(info->id, SCS_TELEMETRY_CONFIG_job) == 0 ||
               std::strcmp(info->id, SCS_TELEMETRY_CONFIG_car_job) == 0) {
        const bool is_car_job = (std::strcmp(info->id, SCS_TELEMETRY_CONFIG_car_job) == 0);
        const bool has_attributes = (info->attributes != nullptr && info->attributes[0].name != nullptr);
        if (!has_attributes) {
            ClearPendingJobContract();
            nismara::core::TelemetryState::Instance().Write([](nismara::core::TelemetrySnapshot& s) {
                if (s.active_job_db_id.empty() && s.job_category != "coach") {
                    s.job_active = false;
                    s.job_category = "truck";
                    s.cargo_id.clear();
                    s.cargo_name.clear();
                    s.cargo_mass_kg = 0.0f;
                    s.origin_city.clear();
                    s.origin_company.clear();
                    s.origin_company_id.clear();
                    s.destination_city.clear();
                    s.destination_company.clear();
                    s.destination_company_id.clear();
                    s.company_rep_available = false;
                    s.company_rep_score = 0.0;
                    s.company_rep_tier = 1;
                    s.company_rep_tier_label.clear();
                    s.company_rep_bonus_pct = 0.0;
                    s.company_rep_source_name.clear();
                    s.company_rep_source_score = 0.0;
                    s.company_rep_dest_name.clear();
                    s.company_rep_dest_score = 0.0;
                    s.contract_deadline_min = 0;
                    s.reward_payout = 0;
                    s.planned_distance_km = 0;
                    s.job_market.clear();
                    s.is_special_job = false;
                }
            });
            return;
        }

        PendingJobContract job{};
        job.active = true;
        job.is_car_job = is_car_job;
        job.cargo_id = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_cargo_id, "unknown_cargo");
        job.cargo = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_cargo, "Unknown Cargo");
        job.mass = GetFloatAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_cargo_mass, 0.0f);
        job.src_city = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_city, "N/A");
        job.src_comp = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_company, "");
        job.src_comp_id = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_company_id, "");
        job.dst_city = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_city, "N/A");
        job.dst_comp = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_company, "");
        job.dst_comp_id = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_company_id, "");
        job.deadline = GetU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_delivery_time, 0);
        job.income = GetU64Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_income, 0);
        job.planned_km = GetU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_planned_distance_km, 0);
        job.special_job = GetBoolAttribute(info->attributes, SCS_TELEMETRY_CONFIG_ATTRIBUTE_special_job, false);
        job.cargo_loaded = is_car_job
            ? true
            : GetBoolAttribute(info->attributes, SCS_TELEMETRY_CONFIG_ATTRIBUTE_is_cargo_loaded, true);
        job.market = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_job_market, "");
        if (job.market.empty()) {
            job.market = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_car_job_market, is_car_job ? "dispatch_job" : "standard");
        }
        job.requires_trailer_couple = DoesMarketRequireTrailerPickup(job.market, is_car_job);

        const auto snap_now = nismara::core::TelemetryState::Instance().GetSnapshot();
        const std::string expected_cat = is_car_job ? "car" : "truck";
        const bool already_tracking_same =
            snap_now.job_active &&
            snap_now.job_category == expected_cat &&
            snap_now.cargo_id == job.cargo_id &&
            snap_now.origin_city == job.src_city &&
            snap_now.destination_city == job.dst_city;

        // Check if this loaded contract matches an already-started Cloud Ongoing Job (Warnet / Multi-PC Continue)
        // so mid-trip saves bypass the initial pickup trailer-couple gate immediately.
        nismara::core::TelemetrySnapshot resume_probe = snap_now;
        resume_probe.job_category = expected_cat;
        resume_probe.cargo_id = job.cargo_id;
        resume_probe.origin_city = job.src_city;
        resume_probe.destination_city = job.dst_city;
        const bool is_cloud_resumed_job =
            TryMatchCloudOngoingJob(resume_probe, snap_now.cloud_ongoing_job);

        // Gate job tracking until cargo is loaded (Cargo/External Market) and trailer is coupled
        // (Freight/External Contracts), so driving to the pickup company does not record damage/miles.
        // Quick Job, ATS Road Trip (car_job), Coaches (bus_job), and Cloud-Resumed ongoing jobs bypass this gate.
        if (!already_tracking_same && !is_cloud_resumed_job && job.requires_trailer_couple) {
            const bool waiting_cargo = !job.cargo_loaded;
            const bool waiting_trailer = !snap_now.trailer_connected;
            if (waiting_cargo || waiting_trailer) {
                {
                    std::lock_guard<std::mutex> lock(g_pending_job_mutex);
                    g_pending_job = job;
                }
                const std::string wait_label = waiting_cargo
                    ? "Menunggu Muat Kargo"
                    : "Menunggu Trailer Terpasang";
                nismara::core::TelemetryState::Instance().Write([&wait_label](nismara::core::TelemetrySnapshot& s) {
                    if (!s.job_active) {
                        s.last_job_status = wait_label;
                    }
                });
                if (nismara::core::IsCompanionAppRunning()) {
                    nismara::core::Logger::Instance().Info(
                        "JOB",
                        "Job accepted (" + job.market + ", " + job.src_city + " -> " + job.dst_city +
                            ") waiting for " + (waiting_cargo ? "cargo loading (cargo.loaded=false)" : "trailer couple (trailer_connected=false)"));
                }
                return;
            }
        }

        ClearPendingJobContract();
        ActivateJobContract(job);
    } else if (std::strcmp(info->id, SCS_TELEMETRY_CONFIG_bus_job) == 0) {
        const bool has_attributes = (info->attributes != nullptr && info->attributes[0].name != nullptr);
        if (!has_attributes) {
            nismara::core::TelemetryState::Instance().Write([](nismara::core::TelemetrySnapshot& s) {
                if (s.active_job_db_id.empty() && s.job_category == "coach") {
                    s.job_active = false;
                    s.job_category = "truck";
                    s.coach_route_fingerprint.clear();
                    s.coach_stages_count = 0;
                    s.coach_current_stage = 0;
                    s.coach_total_passengers = 0;
                    s.coach_stops.clear();
                    s.cargo_id.clear();
                    s.cargo_name.clear();
                    s.origin_city.clear();
                    s.destination_city.clear();
                    s.job_market.clear();
                }
            });
            return;
        }

        const uint32_t stages_count = GetU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_bus_stages_count, 0);
        if (stages_count == 0) {
            return;
        }
        const uint32_t current_stage = GetU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_bus_stages_current, 0);
        const std::string raw_market = GetStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_bus_job_market, "company_job");
        const std::string market = FormatBusMarket(raw_market);
        const uint64_t income = GetU64Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_income, 0);
        const uint32_t planned_km = GetU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_planned_distance_km, 0);

        std::vector<nismara::core::CoachStopInfo> parsed_stops(stages_count + 1);

        // Stop 0 (Origin)
        {
            auto& st0 = parsed_stops[0];
            st0.progressive = 0;
            st0.is_last_stop = false;
            st0.in_game_id = GetIndexedStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_id, 0, "");
            st0.name = GetIndexedStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_name, 0, "Origin");
            st0.type = GetIndexedStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_type, 0, "city");
            st0.type_name = CapitalizeStopType(st0.type);
            st0.passengers_in = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_entering_passengers_planned, 0, 0);
            st0.passengers_out = 0;
            st0.departure_planned = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_departure_time_planned, 0, 0);
            st0.departure_actual = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_departure_time_actual, 0, 0);
        }

        // Stops 1..stages_count
        for (uint32_t s_idx = 0; s_idx < stages_count; ++s_idx) {
            const uint32_t stop_idx = s_idx + 1;
            auto& st = parsed_stops[stop_idx];
            st.progressive = stop_idx;
            st.is_last_stop = (stop_idx == stages_count);
            st.in_game_id = GetIndexedStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_stop_id, s_idx, "");
            st.name = GetIndexedStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_stop_name, s_idx, "Stop");
            st.type = GetIndexedStringAttribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_stop_type, s_idx, "city");
            st.type_name = CapitalizeStopType(st.type);
            st.passengers_out = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_stop_leaving_passengers_planned, s_idx, 0);
            st.arrival_planned = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_stop_arrival_time_planned, s_idx, 0);
            st.arrival_actual = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_stop_arrival_time_actual, s_idx, 0);
            if (st.arrival_actual > 0 && st.arrival_planned > 0) {
                st.delay_minutes = static_cast<int32_t>(st.arrival_actual) - static_cast<int32_t>(st.arrival_planned);
                st.on_time = (st.delay_minutes <= 0);
            }
            if (!st.is_last_stop) {
                st.passengers_in = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_entering_passengers_planned, stop_idx, 0);
                st.departure_planned = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_departure_time_planned, stop_idx, 0);
                st.departure_actual = GetIndexedU32Attribute(*info, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_stop_departure_time_actual, stop_idx, 0);
            } else {
                st.passengers_in = 0;
            }
        }

        uint32_t total_pax = 0;
        std::string fingerprint = raw_market + "|" + std::to_string(stages_count);
        for (const auto& st : parsed_stops) {
            total_pax += st.passengers_in;
            fingerprint += "|" + (st.in_game_id.empty() ? st.name : st.in_game_id);
        }

        bool should_post_start = false;
        bool should_post_stage_cp = false;
        nismara::core::JobStartRequest start_req{};

        const auto acc = nismara::core::TelemetryState::Instance().GetDriverAccount();
        std::string matched_fleet_number;
        if (acc.active_fleet_index >= 0 && acc.active_fleet_index < static_cast<int>(acc.fleets.size())) {
            matched_fleet_number = acc.fleets[acc.active_fleet_index].fleet_number;
        }

        nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
            const bool is_new_contract =
                !s.job_active ||
                s.job_category != "coach" ||
                s.coach_route_fingerprint != fingerprint;

            s.job_active = true;
            s.job_category = "coach";
            s.cargo_id = "Passengers";
            s.cargo_name = "Passengers";
            s.cargo_mass_kg = 0.0f;
            s.origin_city = parsed_stops.front().name;
            s.origin_company = parsed_stops.front().type_name;
            s.destination_city = parsed_stops.back().name;
            s.destination_company = parsed_stops.back().type_name;
            s.contract_deadline_min = parsed_stops.back().arrival_planned;
            s.reward_payout = income;
            s.planned_distance_km = planned_km;
            s.job_market = market;
            s.is_special_job = false;
            s.coach_stages_count = stages_count;
            s.coach_total_passengers = total_pax;
            s.coach_route_fingerprint = fingerprint;
            s.last_job_status = "Active Coach Contract (bus_job)";

            if (is_new_contract) {
                g_has_pos_baseline = false;
                ResetPendingCollision();
                s.coach_stops = parsed_stops;
                s.coach_current_stage = current_stage;
                s.coach_stage_start_driven_km = 0.0f;
                s.coach_satisfaction = 1.0f;
                s.coach_min_satisfaction = 1.0f;
                s.coach_has_satisfaction_sample = false;

                s.job_start_odometer_km = s.odometer_km;
                s.job_session_start_odometer_km = s.odometer_km;
                s.job_last_odometer_km = (s.odometer_km > 0.0f) ? s.odometer_km : -1.0f;
                s.job_resumed_driven_distance_km = 0.0f;
                s.job_driven_distance_km = 0.0f;
                s.job_start_timestamp_sec = static_cast<int64_t>(std::time(nullptr));
                s.job_last_fuel_liters = s.fuel_current;
                s.job_fuel_consumed_liters = 0.0f;
                s.job_max_speed_kmh = s.speed_kmh;
                s.job_fines.clear();
                s.job_incidents.clear();
                s.active_job_db_id.clear();
                s.active_client_job_uuid.clear();

                s.hardcore_speeding_seconds = 0.0f;
                s.hardcore_rest_overdue_minutes = 0;
                s.hardcore_auto_park_used = false;
                s.hardcore_warp_detected = false;
                ResetSpeedAndComfortCounters(s);

                if (nismara::core::IsCompanionAppRunning()) {
                try {
                    const auto game_docs = nismara::core::ConfigManager::Instance().GetGameUserDataDirectory();
                    const auto hc_status = nismara::core::ProfileValidator::ScanProfileSettings(game_docs);
                    s.hardcore_profile_scanned = true;
                    s.hc_traffic_ok = hc_status.traffic_ok;
                    s.hc_fatigue_ok = hc_status.fatigue_ok;
                    s.hc_police_ok = hc_status.police_ok;
                    s.hc_parking_ok = hc_status.parking_ok;
                    s.hc_road_events_ok = hc_status.road_events_ok;
                    s.hc_rain_prob_ok = hc_status.rain_prob_ok;
                    s.hc_advanced_coupling_ok = hc_status.advanced_coupling_ok;
                    s.hc_fuel_simulation_ok = hc_status.fuel_simulation_ok;
                    s.hc_air_brake_ok = hc_status.air_brake_ok;
                    s.hc_forbidden_mods_found = hc_status.has_forbidden_mods;
                    s.hc_forbidden_mods_list.clear();
                    if (hc_status.has_forbidden_mods && !hc_status.forbidden_mods.empty()) {
                        for (size_t i = 0; i < hc_status.forbidden_mods.size(); ++i) {
                            if (i > 0) s.hc_forbidden_mods_list += ", ";
                            s.hc_forbidden_mods_list += hc_status.forbidden_mods[i];
                        }
                    }
                    const bool hc_valid_at_start = AreHardcoreSettingsValid(hc_status, true);
                    s.hardcore_eligible_at_start = hc_valid_at_start;
                    s.hardcore_disqualified = !hc_valid_at_start;
                    s.hardcore_disqualify_reason = hc_valid_at_start ? "" : hc_status.GetSummaryReason(true);
                } catch (...) {}
                }

                s.job_prev_wear_engine = -1.0f;
                s.job_prev_wear_transmission = -1.0f;
                s.job_prev_wear_cabin = -1.0f;
                s.job_prev_wear_chassis = -1.0f;
                s.job_prev_wear_wheels = -1.0f;
                ResetTrailerWearBaselines(s);
                ArmWearBaselineGraceWindow(3);
                s.job_accum_wear_engine = 0.0f;
                s.job_accum_wear_transmission = 0.0f;
                s.job_accum_wear_cabin = 0.0f;
                s.job_accum_wear_chassis = 0.0f;
                s.job_accum_wear_wheels = 0.0f;
                s.job_accum_vehicle_damage = 0.0f;
                ResetTrailerWearAccumulators(s, 0.0f);
                s.job_accum_cargo_damage = 0.0f;

                should_post_start = true;
                start_req.game_id = (s.game_id == "ats" || s.game_id == "amtrucks") ? "2" : "1";
                start_req.game_mode = MapServerModeToGameMode(s.server_mode);
                start_req.market_type = market;
                start_req.job_category = "coach";
                start_req.coach_route_fingerprint = fingerprint;
                start_req.total_passengers = total_pax;
                start_req.stops = s.coach_stops;
                start_req.source_city = s.origin_city;
                start_req.destination_city = s.destination_city;
                start_req.source_company = s.origin_company;
                start_req.destination_company = s.destination_company;
                start_req.cargo_id = "Passengers";
                start_req.cargo_name = "Passengers";
                start_req.cargo_mass_tons = 0.0f;
                start_req.planned_distance_km = planned_km;
                start_req.vehicle_brand = s.truck_brand;
                start_req.vehicle_model = s.truck_name;
                start_req.vehicle_in_game_id = s.truck_in_game_id;
                start_req.fleet_number = matched_fleet_number;
                start_req.has_forbidden_mods = s.hc_forbidden_mods_found;
                start_req.forbidden_mods_summary = s.hc_forbidden_mods_list;
                start_req.hc_traffic_ok = s.hc_traffic_ok;
                start_req.hc_fatigue_ok = s.hc_fatigue_ok;
                start_req.hc_police_ok = s.hc_police_ok;
                start_req.hc_parking_ok = s.hc_parking_ok;
                start_req.hc_road_events_ok = s.hc_road_events_ok;
                start_req.hc_rain_prob_ok = s.hc_rain_prob_ok;
                start_req.hc_advanced_coupling_ok = s.hc_advanced_coupling_ok;
                start_req.hc_fuel_simulation_ok = s.hc_fuel_simulation_ok;
                start_req.hc_air_brake_ok = s.hc_air_brake_ok;
            } else {
                // Same coach route: merge updated planned/actual timings into existing stops
                if (s.coach_stops.size() != parsed_stops.size()) {
                    s.coach_stops = parsed_stops;
                } else {
                    for (size_t i = 0; i < parsed_stops.size(); ++i) {
                        s.coach_stops[i].departure_planned = parsed_stops[i].departure_planned;
                        s.coach_stops[i].departure_actual = parsed_stops[i].departure_actual;
                        s.coach_stops[i].arrival_planned = parsed_stops[i].arrival_planned;
                        s.coach_stops[i].arrival_actual = parsed_stops[i].arrival_actual;
                        if (parsed_stops[i].arrival_actual > 0 && parsed_stops[i].arrival_planned > 0) {
                            s.coach_stops[i].delay_minutes = parsed_stops[i].delay_minutes;
                            s.coach_stops[i].on_time = parsed_stops[i].on_time;
                        }
                    }
                }

                if (current_stage > s.coach_current_stage && current_stage < s.coach_stops.size()) {
                    const float leg_km = std::max(0.0f, s.job_driven_distance_km - s.coach_stage_start_driven_km);
                    const uint32_t reached_stop = std::min<uint32_t>(current_stage, static_cast<uint32_t>(s.coach_stops.size() - 1));
                    for (uint32_t idx = s.coach_current_stage + 1; idx <= reached_stop; ++idx) {
                        auto& st = s.coach_stops[idx];
                        if (idx == reached_stop) {
                            st.driven_distance_km = leg_km;
                        }
                        st.in_game_time_end = (st.arrival_actual > 0)
                            ? static_cast<int64_t>(st.arrival_actual)
                            : static_cast<int64_t>(s.game_time_minutes);
                        st.real_time_end = FormatUtcTimestampNow();
                        st.satisfaction_at_stop = std::round(s.coach_satisfaction * 1000.0f) / 10.0f;
                    }
                    s.coach_stage_start_driven_km = s.job_driven_distance_km;
                    s.coach_current_stage = current_stage;
                    should_post_stage_cp = true;
                    s.job_pending_route_points.clear();
                    s.last_checkpoint_driven_distance_km = s.job_driven_distance_km;
                    s.checkpoint_status = "Halte Tersimpan";
                    s.checkpoint_status_timer = 5.0f;
                }
            }
        });

        if (should_post_start) {
            const bool companion_ok = nismara::core::IsCompanionAppRunning();
            if (!companion_ok) {
                nismara::core::Logger::Instance().Warn("GATEKEEPER", "Skipped coach job tracking: Nismara Companion is not running");
            } else {
                const auto cfg = nismara::core::ConfigManager::Instance().GetConfig();
                const auto snap_now = nismara::core::TelemetryState::Instance().GetSnapshot();
                nismara::core::LocalVaultResumeData resumed_vault{};
                if (!cfg.driver_token.empty() &&
                    nismara::core::LocalJobVault::Instance().TryResumeActiveJob(snap_now, cfg.driver_token, resumed_vault)) {
                    nismara::core::TelemetryState::Instance().Write([&resumed_vault](nismara::core::TelemetrySnapshot& s) {
                        ApplyLocalVaultResumeToSnapshot(s, resumed_vault);
                    });
                    start_req.client_job_uuid = resumed_vault.client_job_uuid;
                    nismara::core::Logger::Instance().Info(
                        "JOB",
                        "Resumed coach job from local vault (uuid=" + resumed_vault.client_job_uuid +
                            ", route=" + snap_now.origin_city + " -> " + snap_now.destination_city + ")");
                    if (resumed_vault.server_job_id.empty()) {
                        nismara::core::ApiClient::Instance().PostJobStartAsync(start_req);
                    }
                } else if (!cfg.driver_token.empty() &&
                           TryMatchCloudOngoingJob(snap_now, snap_now.cloud_ongoing_job) &&
                           nismara::core::LocalJobVault::Instance().BeginJobFromCloudResume(
                               snap_now,
                               snap_now.cloud_ongoing_job,
                               cfg.driver_token,
                               matched_fleet_number,
                               start_req.game_mode,
                               resumed_vault)) {
                    nismara::core::TelemetryState::Instance().Write([&resumed_vault](nismara::core::TelemetrySnapshot& s) {
                        ApplyLocalVaultResumeToSnapshot(s, resumed_vault);
                    });
                    nismara::core::Logger::Instance().Info(
                        "JOB",
                        "Cloud-resumed coach job #" + resumed_vault.server_job_id +
                            " from previous PC/session (driven=" +
                            std::to_string(static_cast<int>(resumed_vault.driven_distance_km)) +
                            " km, route=" + snap_now.origin_city + " -> " + snap_now.destination_city + ")");
                } else {
                    const std::string new_uuid = nismara::core::LocalJobVault::Instance().BeginJob(
                        snap_now, cfg.driver_token, matched_fleet_number, start_req.game_mode);
                    start_req.client_job_uuid = new_uuid;
                    const int64_t init_snap_sec = static_cast<int64_t>(std::time(nullptr));
                    nismara::core::TelemetryState::Instance().Write([&new_uuid, init_snap_sec](nismara::core::TelemetrySnapshot& s) {
                        s.active_client_job_uuid = new_uuid;
                        s.active_job_resumed_from_cloud = false;
                        s.active_job_draft_route_url.clear();
                        s.last_cloud_snapshot_driven_km = 0.0f;
                        s.last_cloud_snapshot_unix_sec = init_snap_sec;
                    });
                    nismara::core::Logger::Instance().Info(
                        "JOB",
                        "Started coach job (uuid=" + new_uuid + ", route=" + snap_now.origin_city + " -> " +
                            snap_now.destination_city + ", stops=" + std::to_string(parsed_stops.size()) +
                            ", pax=" + std::to_string(total_pax) + ", fleet=" +
                            (matched_fleet_number.empty() ? "SEWA" : matched_fleet_number) +
                            ", hcStart=" + (snap_now.hardcore_eligible_at_start ? "OK" : ("NO: " + snap_now.hardcore_disqualify_reason)) + ")");
                    if (cfg.driver_token.empty()) {
                        nismara::core::Logger::Instance().Warn("GATEKEEPER", "Skipped coach /jobs/start: driver_token is empty (not logged in)");
                    } else {
                        nismara::core::ApiClient::Instance().PostJobStartAsync(start_req);
                    }
                }
            }
        } else if (should_post_stage_cp) {
            SaveLocalVaultCheckpointNow("Halte Tersimpan Lokal");
        }

        if (nismara::core::IsCompanionAppRunning()) {
            LogToGame(
                SCS_LOG_TYPE_message,
                "[NismaraTracker] Coach job (%s) stage %u/%u: %s -> %s (%u pax)",
                market.c_str(),
                current_stage + 1,
                stages_count,
                parsed_stops.front().name.c_str(),
                parsed_stops.back().name.c_str(),
                total_pax);
        }
    }
    } catch (...) {}
}

SCSAPI_VOID OnTelemetryGameplayEvent(
    const scs_event_t /*event*/,
    const void* const event_info,
    const scs_context_t /*context*/) {
    if (!event_info) {
        return;
    }

    try {
        const auto* info = static_cast<const scs_telemetry_gameplay_event_t*>(event_info);
        if (!info->id) {
            return;
        }

    if (std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_player_fined) == 0) {
        const auto* off_attr = FindNamedAttr(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_fine_offence,
            SCS_U32_NIL,
            SCS_VALUE_TYPE_string);
        const std::string offence = (off_attr && off_attr->value.value_string.value)
                                        ? off_attr->value.value_string.value
                                        : "police_fine";
        const int64_t fine_amt = GetS64Attribute(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_fine_amount,
            0);

        if (fine_amt > 0) {
            bool fine_added = false;
            nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
                if (s.job_active) {
                    s.job_fines.emplace_back(offence, fine_amt);
                    if (s.job_incidents.size() < 200) {
                        nismara::core::JobIncidentEvent inc{};
                        inc.event_type = "fined";
                        inc.created_at = FormatIsoUtcNow();
                        inc.x = static_cast<int32_t>(std::lround(s.pos_x));
                        inc.z = static_cast<int32_t>(std::lround(s.pos_z));
                        inc.offence = offence;
                        inc.fine_amount = fine_amt;
                        s.job_incidents.push_back(std::move(inc));
                    }
                    fine_added = true;
                }
            });
            if (fine_added) {
                SaveLocalVaultCheckpointNow("Tilang Tercatat Lokal");
            }
            LogToGame(SCS_LOG_TYPE_message, "[NismaraTracker] Traffic fine recorded: %s (%lld)", offence.c_str(), fine_amt);
        }
        return;
    }

    if (std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_player_use_ferry) == 0 ||
        std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_player_use_train) == 0) {
        const bool is_ferry = (std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_player_use_ferry) == 0);
        const auto* src_attr = FindNamedAttr(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_source_name,
            SCS_U32_NIL,
            SCS_VALUE_TYPE_string);
        const std::string src_name = (src_attr && src_attr->value.value_string.value)
                                         ? src_attr->value.value_string.value
                                         : "";
        const auto* tgt_attr = FindNamedAttr(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_target_name,
            SCS_U32_NIL,
            SCS_VALUE_TYPE_string);
        const std::string tgt_name = (tgt_attr && tgt_attr->value.value_string.value)
                                         ? tgt_attr->value.value_string.value
                                         : "";
        const int64_t cost = GetS64Attribute(info->attributes, SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_pay_amount, 0);

        LogToGame(
            SCS_LOG_TYPE_message,
            "[NismaraTracker] In-game transit (%s): %s -> %s (Cost: %lld)",
            is_ferry ? "Ferry" : "Train",
            src_name.c_str(),
            tgt_name.c_str(),
            cost);

        g_has_pos_baseline = false;
        nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
            s.hardcore_in_transit = true;
        });
        return;
    }

    if (std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_job_delivered) == 0 ||
        std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_car_job_delivered) == 0 ||
        std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_bus_job_completed) == 0 ||
        std::strcmp(info->id, "job_finished") == 0) {
        const bool is_bus_completed =
            (std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_bus_job_completed) == 0);
        const bool is_car_completed =
            (std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_car_job_delivered) == 0);
        const int64_t event_revenue = GetS64Attribute(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_revenue,
            0);
        const auto* dist_attr = FindNamedAttr(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_distance_km,
            SCS_U32_NIL,
            SCS_VALUE_TYPE_float);
        const float event_dist_km = dist_attr ? dist_attr->value.value_float.value : 0.0f;

        const auto* cdmg_attr = FindNamedAttr(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_cargo_damage,
            SCS_U32_NIL,
            SCS_VALUE_TYPE_float);
        const float event_cargo_dmg = cdmg_attr ? cdmg_attr->value.value_float.value : 0.0f;

        const auto* pax_sat_attr = FindNamedAttr(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_passenger_satisfaction,
            SCS_U32_NIL,
            SCS_VALUE_TYPE_float);
        const float event_pax_sat = pax_sat_attr ? std::clamp(pax_sat_attr->value.value_float.value, 0.0f, 1.0f) : -1.0f;

        const bool auto_park_used = GetBoolAttribute(
            info->attributes,
            SCS_TELEMETRY_GAMEPLAY_EVENT_ATTRIBUTE_auto_park_used,
            false);

        // Flush any pending collision delta immediately before finalizing outbox
        FlushPendingCollisionIfReady(true);

        // Defensive safeguard for rare no-trailer rigid mods on Freight Market:
        // if a contract was still pending pickup when delivery completed, promote its metadata first.
        {
            PendingJobContract fallback_pending{};
            {
                std::lock_guard<std::mutex> lock(g_pending_job_mutex);
                if (g_pending_job.active) {
                    fallback_pending = g_pending_job;
                    g_pending_job = PendingJobContract{};
                }
            }
            if (fallback_pending.active && !nismara::core::TelemetryState::Instance().GetSnapshot().job_active) {
                nismara::core::Logger::Instance().Warn(
                    "JOB",
                    "Job delivered while pending trailer couple (rigid/no-trailer mod fallback) -> promoting before completion");
                ActivateJobContract(fallback_pending);
            }
        }

        const auto acc = nismara::core::TelemetryState::Instance().GetDriverAccount();
        std::string matched_fleet_number;
        if (acc.active_fleet_index >= 0 && acc.active_fleet_index < static_cast<int>(acc.fleets.size())) {
            matched_fleet_number = acc.fleets[acc.active_fleet_index].fleet_number;
        }

        nismara::core::TelemetrySnapshot final_snap{};
        bool final_is_late = false;
        uint64_t final_in_game_rev = 0;
        std::string final_game_mode = "sp";

        // Fresh Hardcore profile scan at delivery finish (only when Companion is running)
        const bool companion_running_at_finish = nismara::core::IsCompanionAppRunning();
        nismara::core::HardcoreProfileStatus finish_hc_status{};
        if (companion_running_at_finish) {
            try {
                const auto game_docs = nismara::core::ConfigManager::Instance().GetGameUserDataDirectory();
                finish_hc_status = nismara::core::ProfileValidator::ScanProfileSettings(game_docs);
            } catch (...) {}
        }

        nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
            const bool is_coach = is_bus_completed || (s.job_category == "coach");
            const bool is_car = !is_coach && (is_car_completed || (s.job_category == "car"));
            final_game_mode = MapServerModeToGameMode(s.server_mode);
            s.job_category = is_coach ? "coach" : (is_car ? "car" : s.job_category);

            if (finish_hc_status.scanned) {
                s.hardcore_profile_scanned = true;
                s.hc_traffic_ok = finish_hc_status.traffic_ok;
                s.hc_fatigue_ok = finish_hc_status.fatigue_ok;
                s.hc_police_ok = finish_hc_status.police_ok;
                s.hc_parking_ok = finish_hc_status.parking_ok;
                s.hc_road_events_ok = finish_hc_status.road_events_ok;
                s.hc_rain_prob_ok = finish_hc_status.rain_prob_ok;
                s.hc_advanced_coupling_ok = finish_hc_status.advanced_coupling_ok;
                s.hc_fuel_simulation_ok = finish_hc_status.fuel_simulation_ok;
                s.hc_air_brake_ok = finish_hc_status.air_brake_ok;
                s.hc_forbidden_mods_found = finish_hc_status.has_forbidden_mods;
                if (!s.hardcore_disqualified &&
                    !AreHardcoreSettingsValid(finish_hc_status, is_coach || is_car)) {
                    s.hardcore_disqualified = true;
                    s.hardcore_disqualify_reason = "Pengaturan tidak sesuai saat selesai: " + finish_hc_status.GetSummaryReason(is_coach || is_car);
                }
            }

            float driven_km_f = 0.0f;
            if (s.job_driven_distance_km > 0.5f) {
                driven_km_f = s.job_driven_distance_km;
            } else if (event_dist_km > 0.5f) {
                driven_km_f = event_dist_km;
            } else if (s.job_start_odometer_km > 0.0f && s.odometer_km > s.job_start_odometer_km) {
                driven_km_f = s.odometer_km - s.job_start_odometer_km;
            } else {
                driven_km_f = static_cast<float>(s.planned_distance_km);
            }

            if (s.planned_distance_km > 0) {
                const float max_allowed_km = std::max(1.0f, static_cast<float>(s.planned_distance_km) * 1.25f);
                if (driven_km_f > max_allowed_km) {
                    driven_km_f = max_allowed_km;
                }
            }
            s.job_driven_distance_km = std::max(1.0f, driven_km_f);
            s.job_max_speed_kmh = std::max(s.job_max_speed_kmh, s.speed_kmh);

            if (is_coach) {
                const float final_sat = (event_pax_sat >= 0.0f) ? event_pax_sat : s.coach_satisfaction;
                s.coach_satisfaction = final_sat;
                if (!s.coach_stops.empty()) {
                    auto& last_st = s.coach_stops.back();
                    if (last_st.real_time_end.empty()) {
                        last_st.driven_distance_km = std::max(0.0f, s.job_driven_distance_km - s.coach_stage_start_driven_km);
                        last_st.in_game_time_end = (last_st.arrival_actual > 0)
                            ? static_cast<int64_t>(last_st.arrival_actual)
                            : static_cast<int64_t>(s.game_time_minutes);
                        last_st.real_time_end = FormatUtcTimestampNow();
                        last_st.satisfaction_at_stop = std::round(final_sat * 1000.0f) / 10.0f;
                        if (last_st.arrival_planned > 0) {
                            const int64_t arr_act = last_st.in_game_time_end;
                            last_st.delay_minutes = static_cast<int32_t>(arr_act - static_cast<int64_t>(last_st.arrival_planned));
                            last_st.on_time = (last_st.delay_minutes <= 0);
                        }
                    }
                }
            }

            // Use only cumulative incident damage recorded DURING this job across Truck, Coach, and ATS Road Trip Car
            // (never raw pre-existing wear, natural tire wear, or absolute event vehicle wear).
            const float max_veh_wear = s.job_accum_vehicle_damage;
            const float max_trl_wear = (is_coach || is_car) ? 0.0f : s.job_accum_trailer_damage;
            const float max_crg_wear = is_coach ? 0.0f : std::max({s.cargo_damage, event_cargo_dmg, s.job_accum_cargo_damage});
            s.job_accum_vehicle_damage = max_veh_wear;
            s.job_accum_trailer_damage = max_trl_wear;
            s.job_accum_cargo_damage = max_crg_wear;

            final_in_game_rev = (event_revenue > 0) ? static_cast<uint64_t>(event_revenue) : s.reward_payout;

            if (auto_park_used && !is_coach && !is_car) {
                s.hardcore_auto_park_used = true;
                if (!s.hardcore_disqualified) {
                    s.hardcore_disqualified = true;
                    s.hardcore_disqualify_reason = "Fitur Auto Park digunakan";
                }
            }

            if (is_coach && !s.coach_stops.empty() && s.coach_stops.back().arrival_planned > 0) {
                final_is_late = (s.coach_stops.back().delay_minutes > 0);
            } else if (s.contract_deadline_min > 0 && s.game_time_minutes > s.contract_deadline_min) {
                final_is_late = true;
            }

            // Capture complete final snapshot for Write-Ahead Outbox BEFORE clearing state
            final_snap = s;

            s.job_active = false;
            s.job_category = "truck";
            s.coach_route_fingerprint.clear();
            s.coach_stops.clear();
            s.coach_stages_count = 0;
            s.coach_current_stage = 0;
            s.coach_total_passengers = 0;
            s.coach_stage_start_driven_km = 0.0f;
            s.coach_satisfaction = 1.0f;
            s.coach_min_satisfaction = 1.0f;
            s.coach_has_satisfaction_sample = false;
            ResetSpeedAndComfortCounters(s);

            s.active_job_db_id.clear();
            s.active_client_job_uuid.clear();
            s.company_rep_available = false;
            s.company_rep_score = 0.0;
            s.company_rep_tier = 1;
            s.company_rep_tier_label.clear();
            s.company_rep_bonus_pct = 0.0;
            s.company_rep_source_name.clear();
            s.company_rep_source_score = 0.0;
            s.company_rep_dest_name.clear();
            s.company_rep_dest_score = 0.0;
            s.job_incidents.clear();
            s.job_route_points.clear();
            s.job_pending_route_points.clear();
            s.route_has_initial_point = false;
            s.job_resumed_driven_distance_km = 0.0f;
            s.job_session_start_odometer_km = 0.0f;
            s.job_last_odometer_km = -1.0f;
            s.job_driven_distance_km = 0.0f;
            s.last_checkpoint_driven_distance_km = 0.0f;
            s.checkpoint_status = "None";
            s.last_job_status = is_coach ? "Coach Contract Completed" : "Contract Completed (job_finished)";
        });

        nismara::core::Logger::Instance().Info(
            "JOB",
            "Delivered (" + std::string(info->id) + ", cat=" + final_snap.job_category +
                ", dist=" + std::to_string(static_cast<int>(std::round(final_snap.job_driven_distance_km))) +
                " km, autoPark=" + (auto_park_used ? "YES" : "NO") +
                ", hcDisq=" + (final_snap.hardcore_disqualified ? ("YES: " + final_snap.hardcore_disqualify_reason) : "NO") +
                ", profile_cfg=" + (finish_hc_status.active_config_local_path.empty() ? "none" : finish_hc_status.active_config_local_path) + ")");

        if (!nismara::core::IsCompanionAppRunning()) {
            nismara::core::Logger::Instance().Warn("GATEKEEPER", "Skipped job completion sync: Nismara Companion is not running");
        } else {
            const auto cfg = nismara::core::ConfigManager::Instance().GetConfig();
            if (cfg.driver_token.empty()) {
                nismara::core::Logger::Instance().Warn("GATEKEEPER", "Skipped job completion sync: driver_token is empty (not logged in)");
            } else {
                std::string out_uuid;
                if (nismara::core::LocalJobVault::Instance().FinalizeToOutbox(
                        final_snap,
                        cfg.driver_token,
                        matched_fleet_number,
                        final_game_mode,
                        "complete",
                        final_is_late,
                        final_in_game_rev,
                        auto_park_used,
                        out_uuid)) {
                    const int32_t pending_cnt = nismara::core::LocalJobVault::Instance().CountPendingOutbox();
                    nismara::core::TelemetryState::Instance().Write([pending_cnt](nismara::core::TelemetrySnapshot& s) {
                        s.pending_offline_jobs_count = pending_cnt;
                        s.active_job_sync_status = "Mengirim hasil job ke server...";
                    });
                    nismara::core::ApiClient::Instance().FlushPendingOutboxAsync();
                    LogToGame(SCS_LOG_TYPE_message, "[NismaraTracker] Gameplay event: %s -> Finalized to outbox & flushing.", info->id);
                } else {
                    nismara::core::Logger::Instance().Error("OUTBOX", "FinalizeToOutbox(complete) returned false; job completion was not queued");
                }
            }
        }
    } else if (std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_job_cancelled) == 0 ||
               std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_car_job_cancelled) == 0 ||
               std::strcmp(info->id, SCS_TELEMETRY_GAMEPLAY_EVENT_bus_job_cancelled) == 0 ||
               std::strcmp(info->id, "job_cancelled") == 0) {
        const bool had_pending = HasPendingJobContract();
        ClearPendingJobContract();
        const bool was_job_active = nismara::core::TelemetryState::Instance().GetSnapshot().job_active;
        const bool had_vault_job = nismara::core::LocalJobVault::Instance().HasActiveJob();

        if (!was_job_active && !had_vault_job) {
            if (had_pending) {
                nismara::core::Logger::Instance().Info(
                    "JOB",
                    "Pending job cancelled before trailer couple / cargo load (not recorded)");
            }
            nismara::core::TelemetryState::Instance().Write([](nismara::core::TelemetrySnapshot& s) {
                s.last_job_status = "Siaga";
            });
            return;
        }

        FlushPendingCollisionIfReady(true);

        const auto acc = nismara::core::TelemetryState::Instance().GetDriverAccount();
        const std::string matched_fleet_number = ResolveFleetNumberFromAccount(acc);
        nismara::core::TelemetrySnapshot final_snap{};
        std::string final_game_mode = "sp";

        nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
            final_game_mode = MapServerModeToGameMode(s.server_mode);
            final_snap = s;

            s.job_active = false;
            s.job_category = "truck";
            s.coach_route_fingerprint.clear();
            s.coach_stops.clear();
            s.coach_stages_count = 0;
            s.coach_current_stage = 0;
            s.coach_total_passengers = 0;
            s.coach_stage_start_driven_km = 0.0f;
            s.coach_satisfaction = 1.0f;
            s.coach_min_satisfaction = 1.0f;
            s.coach_has_satisfaction_sample = false;
            ResetSpeedAndComfortCounters(s);

            s.active_job_db_id.clear();
            s.active_client_job_uuid.clear();
            s.company_rep_available = false;
            s.company_rep_score = 0.0;
            s.company_rep_tier = 1;
            s.company_rep_tier_label.clear();
            s.company_rep_bonus_pct = 0.0;
            s.company_rep_source_name.clear();
            s.company_rep_source_score = 0.0;
            s.company_rep_dest_name.clear();
            s.company_rep_dest_score = 0.0;
            s.job_incidents.clear();
            s.job_route_points.clear();
            s.job_pending_route_points.clear();
            s.route_has_initial_point = false;
            s.job_resumed_driven_distance_km = 0.0f;
            s.job_session_start_odometer_km = 0.0f;
            s.job_last_odometer_km = -1.0f;
            s.job_driven_distance_km = 0.0f;
            s.last_checkpoint_driven_distance_km = 0.0f;
            s.checkpoint_status = "None";
            s.last_job_status = "Contract Aborted (job_cancelled)";
        });
        if (!nismara::core::IsCompanionAppRunning()) {
            nismara::core::Logger::Instance().Warn("GATEKEEPER", "Skipped job cancel sync: Nismara Companion is not running");
        } else {
            const auto cfg = nismara::core::ConfigManager::Instance().GetConfig();
            if (cfg.driver_token.empty()) {
                nismara::core::Logger::Instance().Warn("GATEKEEPER", "Skipped job cancel sync: driver_token is empty (not logged in)");
            } else {
                std::string out_uuid;
                if (nismara::core::LocalJobVault::Instance().FinalizeToOutbox(
                        final_snap,
                        cfg.driver_token,
                        matched_fleet_number,
                        final_game_mode,
                        "cancel",
                        false,
                        0,
                        false,
                        out_uuid)) {
                    const int32_t pending_cnt = nismara::core::LocalJobVault::Instance().CountPendingOutbox();
                    nismara::core::TelemetryState::Instance().Write([pending_cnt](nismara::core::TelemetrySnapshot& s) {
                        s.pending_offline_jobs_count = pending_cnt;
                        s.active_job_sync_status = "Mengirim pembatalan job...";
                    });
                    nismara::core::ApiClient::Instance().FlushPendingOutboxAsync();
                    LogToGame(SCS_LOG_TYPE_message, "[NismaraTracker] Gameplay event: Job Cancelled -> Finalized to outbox & flushing.");
                } else {
                    nismara::core::Logger::Instance().Error("OUTBOX", "FinalizeToOutbox(cancel) returned false");
                }
            }
        }
    } else if (std::strcmp(info->id, "job_started") == 0) {
        if (!HasPendingJobContract()) {
            nismara::core::TelemetryState::Instance().Write([](nismara::core::TelemetrySnapshot& s) {
                s.job_active = true;
                s.last_job_status = "Active Contract (job_started)";
            });
        }
    }
    } catch (...) {}
}

} // namespace

// ============================================================================
// Exported SCS SDK Entry Points
// ============================================================================

SCSSDK_HEADER

SCSAPI_RESULT scs_telemetry_init(const scs_u32_t version, const scs_telemetry_init_params_t* const params) {
    if (version != SCS_TELEMETRY_VERSION_1_01 && version != SCS_TELEMETRY_VERSION_1_00) {
        return SCS_RESULT_unsupported;
    }
    if (!params) {
        return SCS_RESULT_invalid_parameter;
    }

    try {
        const auto* version_params = static_cast<const scs_telemetry_init_params_v101_t*>(params);
        g_game_log = version_params->common.log;

        // Read game identity first so Logger initializes the correct file (plugin_ets2.log vs plugin_ats.log)
        const std::string game_id = version_params->common.game_id ? version_params->common.game_id : "unknown";
        const std::string game_name = version_params->common.game_name ? version_params->common.game_name : "SCS Game";
        const uint32_t major_ver = SCS_GET_MAJOR_VERSION(version_params->common.game_version);
        const uint32_t minor_ver = SCS_GET_MINOR_VERSION(version_params->common.game_version);

        // Initialize centralized local plugin logger (logs/plugin_ets2.log or plugin_ats.log)
        try {
            nismara::core::Logger::Instance().Initialize(game_id);
            nismara::core::Logger::Instance().Info(
                "INIT",
                "NismaraTracker " NISMARA_VERSION " attached to " + game_name +
                    " (" + game_id + " v" + std::to_string(major_ver) + "." + std::to_string(minor_ver) +
                    ", SDK v1.01)");
        } catch (...) {}

        LogToGame(SCS_LOG_TYPE_message, "[NismaraTracker] SCS Telemetry v1.01 initialized successfully.");

        // Load local configuration (nismara_config.dat)
        try {
            nismara::core::ConfigManager::Instance().Load();
            const auto loaded_cfg = nismara::core::ConfigManager::Instance().GetConfig();
            nismara::core::Logger::Instance().Info(
                "INIT",
                std::string("Config loaded (token=") + (loaded_cfg.driver_token.empty() ? "missing" : "present") +
                    ", companionRunning=" + (nismara::core::IsCompanionAppRunning() ? "yes" : "no") +
                    ", apiBase=" + loaded_cfg.api_base_url + ")");
        } catch (...) {}

        const bool companion_alive_at_init = nismara::core::IsCompanionAppRunning();

        nismara::core::TelemetryState::Instance().Write([&](nismara::core::TelemetrySnapshot& s) {
            s.game_id = game_id;
            s.game_name = game_name;
            s.game_version_major = major_ver;
            s.game_version_minor = minor_ver;
            s.sdk_active = true;
            s.is_paused = true;
        });

        // Always start the lightweight 1s Companion lifecycle & Live Map watchdog thread
        // so opening Nismara Companion mid-game automatically wakes up all deferred subsystems.
        try {
            StartLiveHeartbeatThread();
        } catch (...) {}

        if (companion_alive_at_init) {
            EnsureCompanionSubsystemsStarted();
        } else {
            nismara::core::Logger::Instance().Info(
                "GATEKEEPER",
                "Nismara Companion is not running - standing by (DX11 hooks, profile scan, RPC, and job tracking deferred)");
        }

        // Register core lifecycle & configuration events
        const bool events_ok =
            (version_params->register_for_event(SCS_TELEMETRY_EVENT_frame_start, OnTelemetryFrameStart, nullptr) == SCS_RESULT_ok) &&
            (version_params->register_for_event(SCS_TELEMETRY_EVENT_paused, OnTelemetryPause, nullptr) == SCS_RESULT_ok) &&
            (version_params->register_for_event(SCS_TELEMETRY_EVENT_started, OnTelemetryPause, nullptr) == SCS_RESULT_ok) &&
            (version_params->register_for_event(SCS_TELEMETRY_EVENT_configuration, OnTelemetryConfiguration, nullptr) == SCS_RESULT_ok);

        if (!events_ok) {
            LogToGame(SCS_LOG_TYPE_error, "[NismaraTracker] Failed to register core telemetry events.");
            g_game_log = nullptr;
            return SCS_RESULT_generic_error;
        }

        // Gameplay events require Telemetry SDK v1.01+
        if (version >= SCS_TELEMETRY_VERSION_1_01) {
            version_params->register_for_event(SCS_TELEMETRY_EVENT_gameplay, OnTelemetryGameplayEvent, nullptr);
        }

        // Register periodic channels for truck mechanical metrics, world position, and wear
        const scs_u32_t flags = SCS_TELEMETRY_CHANNEL_FLAG_none;

        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_speed, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelSpeed, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_engine_rpm, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelRpm, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_engine_gear, SCS_U32_NIL, SCS_VALUE_TYPE_s32, flags, OnChannelEngineGear, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_displayed_gear, SCS_U32_NIL, SCS_VALUE_TYPE_s32, flags, OnChannelDisplayedGear, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_engine_enabled, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelEngineEnabled, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_electric_enabled, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelElectricEnabled, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_fuel, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelFuelAmount, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_range, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelFuelRange, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_odometer, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelOdometer, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_parking_brake, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelParkingBrake, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_cruise_control, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelCruiseControl, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_motor_brake, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelMotorBrake, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_retarder_level, SCS_U32_NIL, SCS_VALUE_TYPE_u32, flags, OnChannelRetarder, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_light_high_beam, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelHighBeam, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_hazard_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelHazard, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_differential_lock, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelDiffLock, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_warning, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelFuelWarning, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_fuel_average_consumption, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelFuelAvgConsumption, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_speed_limit, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelSpeedLimit, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_oil_temperature, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelOilTemp, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_water_temperature, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelWaterTemp, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_brake_air_pressure, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelBrakeAirPressure, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_battery_voltage, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelBatteryVoltage, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_local_linear_acceleration, SCS_U32_NIL, SCS_VALUE_TYPE_fvector, flags, OnChannelLinearAcceleration, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_BUS_JOB_CHANNEL_average_satisfaction, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelBusSatisfaction, nullptr);

        // World space position & orientation (dplacement)
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_world_placement, SCS_U32_NIL, SCS_VALUE_TYPE_dplacement, flags, OnChannelWorldPlacement, nullptr);

        // Structural health / wear & trailer connection channels:
        // Use SCS_TELEMETRY_CHANNEL_FLAG_each_frame so:
        //  1) Clean 0.0f trailers & cargo seed their baseline sentinel (-1.0f -> 0.0f) on frame 1
        //     instead of swallowing the very first crash as "pre-existing wear".
        //  2) Mid-trip saves loaded with an already-coupled trailer immediately report connected=true
        //     on frame 1 without waiting for a false->true decouple/recouple transition.
        const scs_u32_t each_frame_flags = SCS_TELEMETRY_CHANNEL_FLAG_each_frame;
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_wear_cabin, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelWear, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_wear_chassis, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelWear, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_wear_wheels, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelWear, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_wear_engine, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelWear, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_wear_transmission, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelWear, nullptr);

        // Register per-index multi-trailer channels (trailer.0 .. trailer.9) with isolated baselines
        // so articulated heavy-haul (jeep dolly + lowboy + booster), B-double, and HCT rigs never
        // miss damage on rear units. Fall back to legacy non-indexed alias ONLY if trailer.0 fails.
        for (size_t i = 0; i < nismara::core::kMaxTelemetryTrailers; ++i) {
            const std::string prefix = "trailer." + std::to_string(i);
            const std::string ch_connected = prefix + ".connected";
            const std::string ch_chassis = prefix + ".wear.chassis";
            const std::string ch_body = prefix + ".wear.body";
            const std::string ch_wheels = prefix + ".wear.wheels";

            const auto ctx_conn = reinterpret_cast<scs_context_t>(static_cast<uintptr_t>(i));
            const auto ctx_chassis = reinterpret_cast<scs_context_t>((static_cast<uintptr_t>(i) << 4) | 0u);
            const auto ctx_body = reinterpret_cast<scs_context_t>((static_cast<uintptr_t>(i) << 4) | 1u);
            const auto ctx_wheels = reinterpret_cast<scs_context_t>((static_cast<uintptr_t>(i) << 4) | 2u);

            const scs_result_t r_conn = version_params->register_for_channel(
                ch_connected.c_str(), SCS_U32_NIL, SCS_VALUE_TYPE_bool, each_frame_flags, OnChannelTrailerConnected, ctx_conn);
            const scs_result_t r_chassis = version_params->register_for_channel(
                ch_chassis.c_str(), SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelTrailerWear, ctx_chassis);
            const scs_result_t r_body = version_params->register_for_channel(
                ch_body.c_str(), SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelTrailerWear, ctx_body);
            const scs_result_t r_wheels = version_params->register_for_channel(
                ch_wheels.c_str(), SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelTrailerWear, ctx_wheels);

            if (i == 0) {
                if (r_conn != SCS_RESULT_ok) {
                    version_params->register_for_channel(
                        SCS_TELEMETRY_TRAILER_CHANNEL_connected, SCS_U32_NIL, SCS_VALUE_TYPE_bool, each_frame_flags, OnChannelTrailerConnected, ctx_conn);
                }
                if (r_chassis != SCS_RESULT_ok) {
                    version_params->register_for_channel(
                        SCS_TELEMETRY_TRAILER_CHANNEL_wear_chassis, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelTrailerWear, ctx_chassis);
                }
                if (r_body != SCS_RESULT_ok) {
                    version_params->register_for_channel(
                        SCS_TELEMETRY_TRAILER_CHANNEL_wear_body, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelTrailerWear, ctx_body);
                }
                if (r_wheels != SCS_RESULT_ok) {
                    version_params->register_for_channel(
                        SCS_TELEMETRY_TRAILER_CHANNEL_wear_wheels, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelTrailerWear, ctx_wheels);
                }
            }
        }

        // Single authoritative cargo damage channel (avoid trailer.0.cargo.damage ping-pong)
        version_params->register_for_channel(SCS_TELEMETRY_JOB_CHANNEL_cargo_damage, SCS_U32_NIL, SCS_VALUE_TYPE_float, each_frame_flags, OnChannelWear, nullptr);

        // Simulation time & navigation channels
        version_params->register_for_channel(SCS_TELEMETRY_CHANNEL_game_time, SCS_U32_NIL, SCS_VALUE_TYPE_u32, flags, OnChannelGameTime, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_CHANNEL_local_scale, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelLocalScale, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_CHANNEL_next_rest_stop, SCS_U32_NIL, SCS_VALUE_TYPE_s32, flags, OnChannelNextRestStop, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_distance, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelNavigationDistance, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_time, SCS_U32_NIL, SCS_VALUE_TYPE_float, flags, OnChannelNavigationTime, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_light_low_beam, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelHudBoolIndicator, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_light_lblinker, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelHudBoolIndicator, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_light_rblinker, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelHudBoolIndicator, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_light_beacon, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelHudBoolIndicator, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_lift_axle_indicator, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelHudBoolIndicator, nullptr);
        version_params->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_trailer_lift_axle_indicator, SCS_U32_NIL, SCS_VALUE_TYPE_bool, flags, OnChannelHudBoolIndicator, nullptr);

        if (companion_alive_at_init) {
            LogToGame(SCS_LOG_TYPE_message, "[NismaraTracker] NISMARA OS v1.0 Telemetry initialized for '%s' (SDK v%u.%u). Press F11 to toggle tablet.",
                      game_id.c_str(), major_ver, minor_ver);
        } else {
            LogToGame(SCS_LOG_TYPE_message, "[NismaraTracker] Standby mode for '%s' (Nismara Companion not running).",
                      game_id.c_str());
        }

        return SCS_RESULT_ok;
    } catch (const std::exception& ex) {
        LogToGame(SCS_LOG_TYPE_error, "[NismaraTracker] Standard exception during init: %s", ex.what());
        return SCS_RESULT_ok;
    } catch (...) {
        LogToGame(SCS_LOG_TYPE_error, "[NismaraTracker] Unexpected exception during init.");
        return SCS_RESULT_ok;
    }
}

SCSAPI_VOID scs_telemetry_shutdown(void) {
    try {
        LogToGame(SCS_LOG_TYPE_message, "[NismaraTracker] Shutting down telemetry session.");
        nismara::core::Logger::Instance().Info("SHUTDOWN", "Telemetry session shutting down cleanly.");
        FlushPendingCollisionIfReady(true);
        SaveLocalVaultCheckpointNow("Sesi Ditutup (Lokal)");
        SaveCloudSnapshotHandoffNow(nullptr);
        StopLiveHeartbeatThread();
        nismara::core::LocalJobVault::Instance().ClearMemoryState();
        nismara::core::RadioLink::Instance().SetRunning(false);
        nismara::core::RadioLink::Instance().Shutdown();
        nismara::core::StoringLink::Instance().Shutdown();
        nismara::core::DiscordRpc::Instance().Shutdown();
        nismara::core::ServerDetector::Instance().Shutdown();
        nismara::hooks::ControllerHotkey::Instance().Shutdown();
        nismara::hooks::Dx11Hook::Instance().Shutdown();
        nismara::core::ApiClient::Instance().Shutdown();
        ClearPendingJobContract();
        g_game_log = nullptr;
        g_last_logged_hc_summary.clear();
        nismara::core::TelemetryState::Instance().Reset();
    } catch (...) {}
}

SCSSDK_FOOTER

