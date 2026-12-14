#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "core/telemetry_state.hpp"

namespace nismara::core {

struct LocalVaultResumeData {
    std::string client_job_uuid{};
    std::string server_job_id{};
    int64_t started_at_sec{0};
    double driven_distance_km{0.0};
    double fuel_used_liters{0.0};
    float max_speed_kmh{0.0f};
    float average_speed_kmh{0.0f};
    float accum_vehicle_damage{0.0f};
    float accum_trailer_damage{0.0f};
    float accum_cargo_damage{0.0f};
    int64_t duration_seconds{0};
    bool hardcore_eligible_at_start{true};
    bool hardcore_disqualified{false};
    std::string hardcore_disqualify_reason{};
    float speeding_seconds{0.0f};
    bool sustained_race_miles{false};
    bool sustained_invalid_stats{false};
    float max_continuous_overspeed_sec{0.0f};
    float max_continuous_invalid_sec{0.0f};
    float comfort_score{100.0f};
    float max_lateral_g{0.0f};
    float max_braking_g{0.0f};
    int32_t harsh_braking_count{0};
    int32_t sharp_turn_count{0};
    int32_t hard_accel_count{0};
    uint32_t coach_current_stage{0};
    float coach_satisfaction{1.0f};
    float coach_min_satisfaction{1.0f};
    std::vector<CoachStopInfo> coach_stops{};
    std::vector<std::pair<std::string, int64_t>> fines{};
    std::vector<JobIncidentEvent> incidents{};
    std::vector<RoutePoint> route_path{};
    bool resumed_from_cloud{false};
    std::string draft_route_url{};
    double locked_cargo_price{1.5};
    bool is_special_contract{false};
};

struct PendingOutboxEntry {
    std::filesystem::path file_path{};
    std::string client_job_uuid{};
    std::string json_payload{};
    int64_t ended_at_sec{0};
};

/**
 * @brief Cross-process non-blocking mutex guard (`Global\NismaraOutboxSyncLock`)
 *        preventing concurrent outbox sync between NismaraTracker.dll and Nismara Companion.
 */
class ScopedOutboxSyncLock {
public:
    ScopedOutboxSyncLock();
    ~ScopedOutboxSyncLock();

    ScopedOutboxSyncLock(const ScopedOutboxSyncLock&) = delete;
    ScopedOutboxSyncLock& operator=(const ScopedOutboxSyncLock&) = delete;

    bool IsLocked() const noexcept { return locked_; }

private:
    void* handle_{nullptr};
    bool locked_{false};
};

/**
 * @brief Local-First Encrypted Job Vault (`NSMJOB1`) + HMAC Hash Chain Recorder.
 *
 * Manages:
 *  - Active job black-box: `%LOCALAPPDATA%\Nismara Companion\data\jobs\active_<game>.nsmjob`
 *    (Single-writer: ONLY touched by NismaraTracker.dll with atomic `.tmp -> rename`)
 *  - Write-Ahead Outbox: `%LOCALAPPDATA%\Nismara Companion\data\pending_jobs\<uuid>.nsmjob`
 *    (Atomic handoff: `.tmp` ignored by both plugin and Companion)
 */
class LocalJobVault {
public:
    static LocalJobVault& Instance();

    LocalJobVault(const LocalJobVault&) = delete;
    LocalJobVault& operator=(const LocalJobVault&) = delete;

    /**
     * @brief Attempts to load and verify `active_<game>.nsmjob` for multi-session resume
     *        (works 100% offline and online). Returns true if the stored job matches the
     *        active in-game contract and restores the internal HMAC hash chain state.
     */
    bool TryResumeActiveJob(
        const TelemetrySnapshot& snap,
        const std::string& driver_token,
        LocalVaultResumeData& out_resume);

    /**
     * @brief Starts a brand-new local job journal, creates a fresh UUID v4 and genesis hash
     *        `chain[0]`, and atomically writes `active_<game>.nsmjob`.
     */
    std::string BeginJob(
        const TelemetrySnapshot& snap,
        const std::string& driver_token,
        const std::string& fleet_number,
        const std::string& game_mode);

    /**
     * @brief Hydrates a new local vault on PC #2 (Warnet / DeepFreeze) from a cloud
     *        `ongoingJob` snapshot returned by `/api/tracker/me`, seeding Session-1 metrics
     *        into a fresh monotonic Hash Chain and requesting Companion to fetch `draft/<jobId>`.
     */
    bool BeginJobFromCloudResume(
        const TelemetrySnapshot& snap,
        const CloudOngoingJobResume& cloud,
        const std::string& driver_token,
        const std::string& fleet_number,
        const std::string& game_mode,
        LocalVaultResumeData& out_resume);

    /**
     * @brief Stamps cloud-resume metadata & requests draft route hydration when `/jobs/start`
     *        returns `resumed: true` (race case where save loaded before `/me` finished).
     */
    void MarkCloudResumedDraftUrl(
        const std::string& server_job_id,
        const std::string& draft_route_url,
        const std::string& driver_token);

    /**
     * @brief Writes an atomic handoff file to `data/pending_snapshots/<jobId>.nsmsnap`
     *        so Nismara Companion uploads ~1 KB metadata + gzipped `draft/<jobId>` to R2
     *        with zero blocking network I/O on the game thread.
     */
    bool WriteCloudSnapshotHandoff(
        const TelemetrySnapshot& snap,
        const std::string& game_mode) const;

    /**
     * @brief Requests Nismara Companion to download `draft/<jobId>` from R2 into
     *        `data/jobs/cloud_route_<jobId>.json` for seamless Session-1 + Session-2 route merging.
     */
    static bool WriteHydrateDraftRouteRequest(
        const std::string& server_job_id,
        const std::string& draft_route_url);

    /**
     * @brief Stamps the server-assigned `jobId` onto the active local journal once
     *        `POST /api/tracker/jobs/start` succeeds online.
     */
    void UpdateServerJobId(const std::string& server_job_id, const std::string& driver_token);

    /**
     * @brief Updates active vehicle metadata when the game swaps vehicles right after job start
     *        (e.g. Quick Job truck assignment or HaulMP courier van swap).
     */
    void UpdateActiveVehicle(
        const std::string& brand,
        const std::string& model,
        const std::string& in_game_id,
        const std::string& fleet_number,
        const std::string& driver_token);

    /**
     * @brief Appends a monotonic checkpoint segment (`seq = 1..k`) to the HMAC hash chain
     *        and atomically persists `active_<game>.nsmjob` (~1 ms, 0 network calls).
     */
    bool AppendCheckpoint(
        const TelemetrySnapshot& snap,
        const std::string& driver_token,
        const std::string& fleet_number,
        const std::string& game_mode);

    /**
     * @brief Write-Ahead Finalization: seals the terminal HMAC hash (`chainEnd`), writes the
     *        complete ready-to-POST payload atomically to `pending_jobs/<uuid>.nsmjob`, and
     *        removes `active_<game>.nsmjob`.
     * @param end_event "complete" or "cancel"
     * @param is_late Only used when end_event == "complete"
     * @param in_game_revenue Only used when end_event == "complete"
     * @param auto_park_used Only used when end_event == "complete"
     */
    bool FinalizeToOutbox(
        const TelemetrySnapshot& snap,
        const std::string& driver_token,
        const std::string& fleet_number,
        const std::string& game_mode,
        const std::string& end_event,
        bool is_late,
        uint64_t in_game_revenue,
        bool auto_park_used,
        std::string& out_client_job_uuid);

    /**
     * @brief Returns the number of `.nsmjob` files currently waiting in `pending_jobs/`.
     */
    int32_t CountPendingOutbox() const;

    /**
     * @brief Lists and unseals all `.nsmjob` outbox entries sorted FIFO by `endedAt`.
     *        Ignores `.tmp` files automatically.
     */
    std::vector<PendingOutboxEntry> LoadPendingOutbox(const std::string& driver_token) const;

    /**
     * @brief Deletes a successfully synced outbox file.
     */
    bool RemovePendingOutbox(const std::filesystem::path& file_path) const;

    /**
     * @brief Moves a permanently rejected / corrupted outbox file into `quarantine_jobs/`.
     */
    bool QuarantinePendingOutbox(const std::filesystem::path& file_path) const;

    /**
     * @brief Clears in-memory active state without deleting disk files (e.g., on SDK shutdown).
     */
    void ClearMemoryState();

    bool HasActiveJob() const;
    std::string GetActiveClientJobUuid() const;

private:
    LocalJobVault() = default;
    ~LocalJobVault() = default;

    struct ChainSegment {
        int32_t seq{0};
        int64_t mono_delta_ms{0};
        int64_t driven_km_10{0};
        int64_t fuel_l_10{0};
        int32_t max_spd{0};
        int32_t dmg_veh{0};
        int32_t dmg_trl{0};
        int32_t dmg_crg{0};
        int32_t fines_count{0};
        int32_t hc_disq{0};
        std::string hash{};
    };

    struct ActiveState {
        bool active{false};
        std::string client_job_uuid{};
        std::string server_job_id{};
        std::string game_id{"1"}; // "1" = ETS2, "2" = ATS
        std::string game_mode{"sp"};
        std::string market_type{"Freight Market"};
        std::string job_category{"truck"};
        std::string coach_route_fingerprint{};
        std::string source_city{};
        std::string destination_city{};
        std::string source_company{};
        std::string destination_company{};
        std::string cargo_id{};
        std::string cargo_name{};
        float cargo_mass_tons{0.0f};
        uint32_t planned_distance_km{0};
        std::string vehicle_brand{};
        std::string vehicle_model{};
        std::string vehicle_in_game_id{};
        std::string fleet_number{};

        // Start-time Hardcore snapshot
        bool hardcore_eligible_at_start{true};
        bool has_forbidden_mods{false};
        std::string forbidden_mods_summary{};
        bool hc_traffic_ok{false};
        bool hc_fatigue_ok{false};
        bool hc_police_ok{false};
        bool hc_parking_ok{false};
        bool hc_road_events_ok{false};
        bool hc_rain_prob_ok{false};
        bool hc_advanced_coupling_ok{false};
        bool hc_fuel_simulation_ok{false};
        bool hc_air_brake_ok{false};

        // Hash Chain State
        std::string token_sha256{};
        int64_t started_at_sec{0};
        int64_t start_mono_ms{0};
        int64_t accumulated_mono_ms{0};
        uint64_t session_mono_origin_ms{0};
        std::string genesis_hash{};
        std::string last_hash{};
        std::vector<ChainSegment> segments{};

        // Monotonic High-Water Marks
        int64_t last_mono_delta_ms{0};
        int64_t last_driven_km_10{0};
        int64_t last_fuel_l_10{0};
        int32_t last_max_spd{0};
        int32_t last_dmg_veh{0};
        int32_t last_dmg_trl{0};
        int32_t last_dmg_crg{0};
        int32_t last_fines_count{0};
        int32_t last_hc_disq{0};

        // Hybrid Cloud Resume metadata
        bool resumed_from_cloud{false};
        std::string draft_route_url{};
    };

    static std::string NormalizeGameIdStr(const std::string& raw);
    static std::filesystem::path GetActiveJobPath(const std::string& game_id_str);
    static bool AtomicWriteSealedFile(const std::filesystem::path& target_path, const std::string& content);
    static bool ReadFileToString(const std::filesystem::path& file_path, std::string& out_content);
    int64_t ComputeCurrentMonoDeltaMsLocked() const;
    bool PersistActiveStateLocked(const TelemetrySnapshot& snap, const std::string& driver_token);

    mutable std::mutex mutex_;
    ActiveState active_{};
};

} // namespace nismara::core
