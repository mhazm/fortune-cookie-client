#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/telemetry_state.hpp"

namespace nismara::core {

struct JobStartRequest {
    std::string client_job_uuid{};     // Local-first UUID v4 for idempotent sync
    std::string game_id{"1"};          // "1" = ETS2, "2" = ATS
    std::string game_mode{"sp"};       // "sp", "truckersmp", "haulmp"
    std::string market_type{"Freight Market"};
    std::string job_category{"truck"}; // "truck", "car", "coach"
    std::string coach_route_fingerprint{};
    uint32_t total_passengers{0};
    std::vector<CoachStopInfo> stops{};
    std::string source_city{};
    std::string destination_city{};
    std::string source_company{};
    std::string source_company_id{};
    std::string destination_company{};
    std::string destination_company_id{};
    std::string cargo_id{};
    std::string cargo_name{};
    float cargo_mass_tons{0.0f};
    uint32_t planned_distance_km{0};
    std::string vehicle_brand{};
    std::string vehicle_model{};
    std::string vehicle_in_game_id{};
    std::string fleet_number{};

    // Initial Hardcore Simulation & Anti-Cheat Validation at Start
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
};

struct JobCompleteRequest {
    std::string job_id{};
    std::string game_id{"1"};
    std::string game_mode{"sp"};
    std::string job_category{"truck"};
    uint32_t total_passengers{0};
    std::vector<CoachStopInfo> stops{};
    float passenger_satisfaction{100.0f};
    float min_passenger_satisfaction{100.0f};
    float average_speed_kmh{0.0f};
    bool sustained_race_miles{false};
    bool sustained_invalid_stats{false};
    float max_continuous_overspeed_sec{0.0f};
    float max_continuous_invalid_sec{0.0f};
    float speed_grace_window_sec{20.0f};
    float invalid_grace_window_sec{10.0f};
    float comfort_score{100.0f};
    float max_lateral_g{0.0f};
    float max_braking_g{0.0f};
    int32_t harsh_braking_count{0};
    int32_t sharp_turn_count{0};
    int32_t hard_accel_count{0};
    uint32_t distance_km{0};
    int64_t duration_seconds{0};
    float fuel_used_liters{0.0f};
    float max_speed_kmh{0.0f};
    int32_t vehicle_damage_pct{0};
    int32_t trailer_damage_pct{0};
    int32_t cargo_damage_pct{0};
    uint64_t in_game_revenue{0};
    bool is_hardcore{false};
    float hardcore_rating{5.0f};
    bool is_hardcore_eligible{false};
    bool is_hardcore_eligible_at_start{true};
    bool hardcore_disqualified_during_trip{false};
    std::string hardcore_mid_trip_reason{};
    float speeding_seconds{0.0f};
    int32_t rest_overdue_minutes{0};
    bool is_late{false};
    bool auto_park_used{false};
    bool warp_detected{false};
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
    std::string vehicle_in_game_id{};
    std::string fleet_number{};
    std::vector< std::pair<std::string, int64_t> > fines{};
    std::vector<RoutePoint> route_path{};
};

struct JobCheckpointRequest {
    std::string job_id{};
    std::string game_id{"1"};
    std::string job_category{"truck"};
    uint32_t current_stage{0};
    std::vector<CoachStopInfo> stops{};
    float passenger_satisfaction{100.0f};
    float min_passenger_satisfaction{100.0f};
    float average_speed_kmh{0.0f};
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
    double driven_distance_km{0.0};
    double fuel_used_liters{0.0};
    float max_speed_kmh{0.0f};
    std::vector< std::pair<std::string, int64_t> > fines{};
    float accum_vehicle_damage{0.0f};
    float accum_trailer_damage{0.0f};
    float accum_cargo_damage{0.0f};
    int64_t duration_seconds{0};
    double last_pos_x{0.0};
    double last_pos_y{0.0};
    double last_pos_z{0.0};
    bool hardcore_disqualified{false};
    std::string hardcore_disqualify_reason{};
    std::vector<RoutePoint> new_route_points{};
};

struct LiveTelemetryRequest {
    std::string game_id{"1"};
    std::string map_id{};
    std::string map_name{};
    std::string job_id{};
    std::string fleet_number{};
    std::string job_category{"truck"};
    std::string vehicle_type{"truck"};
    float passenger_satisfaction{100.0f};
    double x{0.0};
    double y{0.0};
    double z{0.0};
    float speed{0.0f};
    float heading{0.0f};
    int32_t gear{0};
    double driven_distance_km{0.0};
    bool is_paused{false};
    std::string server_type{"Singleplayer"};
    std::string server_name{};
    std::string source_city{};
    std::string destination_city{};
    std::string cargo_name{};
    uint32_t planned_distance_km{0};
    uint32_t remaining_distance_km{0};
};

struct JobCancelRequest {
    std::string job_id{};
    std::string game_id{"1"};
};

/**
 * @brief Asynchronous native WinHTTP client for synchronizing the driver's
 *        MongoDB account profile from nismara-tracker-server (/api/tracker/me),
 *        submitting job lifecycle events (/api/tracker/jobs/*),
 *        and downloading remote wallpaper images.
 */
class ApiClient {
public:
    static ApiClient& Instance();

    ApiClient(const ApiClient&) = delete;
    ApiClient& operator=(const ApiClient&) = delete;

    /**
     * @brief Triggers an asynchronous account synchronization on a background worker thread.
     */
    void SyncAccountAsync();

    /**
     * @brief Submits a job start event (POST /api/tracker/jobs/start) on a background worker thread.
     */
    void PostJobStartAsync(const JobStartRequest& req);

    /**
     * @brief Submits a job completion event (POST /api/tracker/jobs/complete) on a background worker thread.
     */
    void PostJobCompleteAsync(const JobCompleteRequest& req);

    /**
     * @brief Submits a mid-trip checkpoint event (POST /api/tracker/jobs/checkpoint) on a background worker thread.
     */
    void PostJobCheckpointAsync(const JobCheckpointRequest& req);

    /**
     * @brief Submits a lightweight live telemetry GPS ping (POST /api/tracker/telemetry/live) on a background worker thread.
     */
    void PostLiveTelemetryAsync(const LiveTelemetryRequest& req);

    /**
     * @brief Performs an emergency synchronous checkpoint flush upon game crash or unhandled exception.
     */
    void EmergencyFlushCheckpoint();

    /**
     * @brief Submits a job cancellation event (POST /api/tracker/jobs/cancel) on a background worker thread.
     */
    void PostJobCancelAsync(const JobCancelRequest& req);

    /**
     * @brief Drains all `.nsmjob` files in `pending_jobs/` FIFO to POST /api/tracker/jobs/sync-offline
     *        under cross-process mutex `Global\NismaraOutboxSyncLock`.
     */
    void FlushPendingOutboxAsync();

    /**
     * @brief Redeems/pays penalty points using Nismara Cash (NC) via POST /api/tracker/points/pay.
     */
    void PayPenaltyPointsAsync(int32_t points_to_pay);

    /**
     * @brief Uses penalty removal tickets from garage Safebox via POST /api/tracker/points/use-ticket.
     */
    void UsePenaltyTicketAsync(int32_t tickets_to_use);

    /**
     * @brief Downloads a wallpaper image from an HTTP/HTTPS URL on a background thread,
     *        saves it into plugins/wallpapers/, and applies it to Lock Screen / Home Screen.
     */
    void DownloadWallpaperFromUrlAsync(
        const std::string& url,
        bool apply_lockscreen,
        bool apply_homescreen);

    /**
     * @brief Clears current authenticated profile state and marks status as Disconnected.
     */
    void DisconnectAccount();

    /**
     * @brief Returns true if an HTTP sync request is currently in progress.
     */
    bool IsSyncing() const noexcept { return is_syncing_.load(); }

    /**
     * @brief Returns true if a wallpaper download is currently in progress.
     */
    bool IsDownloadingWallpaper() const noexcept { return is_downloading_wallpaper_.load(); }

    /**
     * @brief Returns status text for the last wallpaper download operation.
     */
    std::string GetWallpaperDownloadStatus() const;

    /**
     * @brief Waits for any active background request thread to complete before DLL unload.
     */
    void Shutdown();

private:
    ApiClient() = default;
    ~ApiClient() = default;

    void ExecuteSyncWorker(std::string base_url, std::string token, std::string steam_id, std::string game_id);
    void ExecuteJobPostWorker(std::string endpoint, std::string json_body, std::string event_kind);
    void ExecuteOutboxFlushWorker();
    void ExecuteJobCheckpointWorker(std::string endpoint, std::string json_body);
    void ExecuteLiveTelemetryWorker(std::string endpoint, std::string json_body);
    void ExecutePointsWorker(std::string endpoint, std::string json_body, std::string action_type);
    void ExecuteWallpaperDownloadWorker(std::string url, bool apply_lockscreen, bool apply_homescreen);
    void SetWallpaperStatus(const std::string& msg);

    void EnqueueTask(std::function<void()> fn);
    void EnqueueLiveTask(std::function<void()> fn);
    void TaskWorkerLoop();
    void LiveWorkerLoop();

    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<std::function<void()>> task_queue_{};
    std::thread task_worker_{};

    std::mutex live_mutex_;
    std::condition_variable live_cv_;
    std::function<void()> pending_live_task_{};
    std::thread live_worker_{};

    mutable std::mutex status_mutex_;
    std::string wallpaper_status_{};
    std::atomic<bool> is_syncing_{false};
    std::atomic<bool> is_checkpointing_{false};
    std::atomic<bool> is_flushing_outbox_{false};
    std::atomic<bool> is_posting_live_{false};
    std::atomic<bool> is_downloading_wallpaper_{false};
    std::atomic<bool> shutting_down_{false};
};

} // namespace nismara::core
