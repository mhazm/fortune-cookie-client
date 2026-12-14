#include "core/discord_rpc.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <string>
#include <vector>

#include "json.hpp"

#include "core/companion_gate.hpp"
#include "core/config_manager.hpp"
#include "core/logger.hpp"
#include "core/telemetry_state.hpp"

namespace nismara::core {

namespace {

constexpr uint32_t kOpHandshake = 0;
constexpr uint32_t kOpFrame = 1;
constexpr uint32_t kOpClose = 2;

std::string TruncateUtf8Safe(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return s.substr(0, cut);
}

std::string NormalizeDiscordField(const std::string& raw, const std::string& fallback) {
    std::string out = raw.empty() ? fallback : raw;
    if (out.size() < 2) {
        out = fallback;
    }
    return TruncateUtf8Safe(out, 120);
}

std::string BuildShortVehicleLabel(const std::string& brand_raw, const std::string& model_raw) {
    auto trim = [](std::string s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
        return s;
    };
    auto to_lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return s;
    };

    std::string brand = trim(brand_raw);
    std::string model = trim(model_raw);

    // Strip redundant " Trucks" suffix (e.g. "Renault Trucks" -> "Renault")
    const std::string lower_brand = to_lower(brand);
    if (lower_brand.size() > 7 && lower_brand.substr(lower_brand.size() - 7) == " trucks") {
        brand = trim(brand.substr(0, brand.size() - 7));
    }

    if (brand.empty()) return model;
    if (model.empty()) return brand;

    const std::string lb = to_lower(brand);
    const std::string lm = to_lower(model);
    if (lm.rfind(lb, 0) == 0) {
        return model; // Avoid "Renault Renault Magnum"
    }
    return brand + " " + model;
}

} // namespace

DiscordRpc& DiscordRpc::Instance() {
    static DiscordRpc instance;
    return instance;
}

void DiscordRpc::Initialize() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_.load()) return;

    stop_requested_.store(false);
    running_.store(true);
    dirty_ = true;
    session_start_epoch_ = static_cast<int64_t>(std::time(nullptr));

    worker_ = std::thread(&DiscordRpc::WorkerLoop, this);
}

void DiscordRpc::NotifyStateChanged() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        dirty_ = true;
    }
    cv_.notify_one();
}

void DiscordRpc::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_.load()) return;
        stop_requested_.store(true);
    }
    cv_.notify_all();

    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false);
}

bool DiscordRpc::SendFrame(uint32_t opcode, const std::string& json_payload) {
    if (!pipe_handle_ || pipe_handle_ == INVALID_HANDLE_VALUE) {
        return false;
    }

    const uint32_t len = static_cast<uint32_t>(json_payload.size());
    std::vector<char> packet(8 + len);
    std::memcpy(packet.data(), &opcode, 4);
    std::memcpy(packet.data() + 4, &len, 4);
    if (len > 0) {
        std::memcpy(packet.data() + 8, json_payload.data(), len);
    }

    DWORD written = 0;
    const BOOL ok = WriteFile(
        static_cast<HANDLE>(pipe_handle_),
        packet.data(),
        static_cast<DWORD>(packet.size()),
        &written,
        nullptr);

    if (!ok || written != packet.size()) {
        DisconnectPipe(false);
        return false;
    }
    return true;
}

void DiscordRpc::DrainPipeInput(uint32_t max_wait_ms) {
    if (!pipe_handle_ || pipe_handle_ == INVALID_HANDLE_VALUE) return;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(max_wait_ms);
    while (std::chrono::steady_clock::now() <= deadline) {
        DWORD bytes_avail = 0;
        if (!PeekNamedPipe(static_cast<HANDLE>(pipe_handle_), nullptr, 0, nullptr, &bytes_avail, nullptr)) {
            DisconnectPipe(false);
            return;
        }
        if (bytes_avail > 0) {
            std::vector<char> trash(std::min<DWORD>(bytes_avail, 4096));
            DWORD bytes_read = 0;
            if (!ReadFile(static_cast<HANDLE>(pipe_handle_), trash.data(), static_cast<DWORD>(trash.size()), &bytes_read, nullptr)) {
                DisconnectPipe(false);
                return;
            }
            if (bytes_avail <= trash.size()) {
                return;
            }
        } else {
            if (max_wait_ms == 0) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    }
}

bool DiscordRpc::ConnectPipe(const std::string& client_id) {
    if (client_id.empty()) return false;

    if (pipe_handle_ && pipe_handle_ != INVALID_HANDLE_VALUE) {
        if (connected_client_id_ == client_id) {
            return true;
        }
        DisconnectPipe(true);
    }

    for (int i = 0; i < 10; ++i) {
        const std::string pipe_name = "\\\\.\\pipe\\discord-ipc-" + std::to_string(i);
        HANDLE h = CreateFileA(
            pipe_name.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr);

        if (h != INVALID_HANDLE_VALUE) {
            pipe_handle_ = h;
            nlohmann::json handshake = {
                {"v", 1},
                {"client_id", client_id}
            };
            if (SendFrame(kOpHandshake, handshake.dump())) {
                DrainPipeInput(350);
                if (pipe_handle_ && pipe_handle_ != INVALID_HANDLE_VALUE) {
                    connected_client_id_ = client_id;
                    return true;
                }
            }
            DisconnectPipe(false);
        }
    }

    return false;
}

void DiscordRpc::DisconnectPipe(bool send_clear) {
    if (!pipe_handle_ || pipe_handle_ == INVALID_HANDLE_VALUE) {
        pipe_handle_ = nullptr;
        connected_client_id_.clear();
        return;
    }

    if (send_clear) {
        try {
            nlohmann::json clear_cmd = {
                {"cmd", "SET_ACTIVITY"},
                {"args", {
                    {"pid", static_cast<uint32_t>(GetCurrentProcessId())},
                    {"activity", nullptr}
                }},
                {"nonce", "nsm-clear-" + std::to_string(++nonce_counter_)}
            };
            SendFrame(kOpFrame, clear_cmd.dump());
            SendFrame(kOpClose, "{}");
        } catch (...) {}
    }

    if (pipe_handle_ && pipe_handle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(static_cast<HANDLE>(pipe_handle_));
    }
    pipe_handle_ = nullptr;
    connected_client_id_.clear();
}

void DiscordRpc::UpdateActivity() {
    const auto cfg = ConfigManager::Instance().GetConfig();
    const auto acc = TelemetryState::Instance().GetDriverAccount();
    const auto snap = TelemetryState::Instance().GetSnapshot();

    const bool companion_running = IsCompanionAppRunning();
    const bool rpc_enabled = cfg.discord_rpc_enabled;
    const bool has_client_id = !acc.discord_rpc_client_id.empty();

    // Only report a blocked RPC state once it has persisted for a while, so the
    // normal startup race (RPC thread runs before /me finishes) stays quiet.
    static auto blocked_since = std::chrono::steady_clock::time_point{};
    static bool logged_blocked = false;
    static bool logged_connect_fail = false;

    if (!rpc_enabled || !has_client_id || !companion_running) {
        const auto now_tp = std::chrono::steady_clock::now();
        if (blocked_since.time_since_epoch().count() == 0) {
            blocked_since = now_tp;
        }
        const auto blocked_sec =
            std::chrono::duration_cast<std::chrono::seconds>(now_tp - blocked_since).count();

        if (!logged_blocked && blocked_sec >= 30) {
            logged_blocked = true;
            const std::string reason =
                !rpc_enabled
                    ? "disabled in Companion settings"
                    : (!has_client_id
                           ? "waiting for account sync (client_id not received yet)"
                           : "Nismara Companion not running");
            Logger::Instance().Info("RPC", "Discord RPC paused: " + reason);
        }
        DisconnectPipe(true);
        return;
    }

    blocked_since = {};
    logged_blocked = false;

    if (!ConnectPipe(acc.discord_rpc_client_id)) {
        if (!logged_connect_fail) {
            logged_connect_fail = true;
            Logger::Instance().Warn("RPC", "Discord IPC connect failed (is Discord running?)");
        }
        return;
    }
    logged_connect_fail = false;

    const bool is_ats = (snap.game_id == "ats" || snap.game_id == "amtrucks");
    const std::string game_short = is_ats ? "ATS" : "ETS2";
    const std::string game_full = is_ats ? "American Truck Simulator" : "Euro Truck Simulator 2";
    const std::string server_mode = snap.server_mode.empty() ? "Singleplayer" : snap.server_mode;
    const int speed_int = std::max(0, static_cast<int>(std::lround(snap.speed_kmh)));
    const std::string vehicle_label = BuildShortVehicleLabel(snap.truck_brand, snap.truck_name);

    // UTF-8 safe symbols for Discord Rich Presence
    constexpr const char* kArrow = "\xE2\x86\x92";       // →
    constexpr const char* kDot = "\xE2\x80\xA2";         // •
    constexpr const char* kTruckIcon = "\xF0\x9F\x9A\x9A"; // 🚚
    constexpr const char* kBusIcon = "\xF0\x9F\x9A\x8C";   // 🚌
    constexpr const char* kCarIcon = "\xF0\x9F\x9A\x97";   // 🚗

    std::string fleet_part;
    if (acc.active_fleet_index >= 0 && acc.active_fleet_index < static_cast<int>(acc.fleets.size())) {
        const auto& fl = acc.fleets[acc.active_fleet_index];
        if (!fl.fleet_number.empty()) {
            fleet_part = std::string(" ") + kDot + " " + fl.fleet_number;
        }
    }

    // Compute live remaining distance in km (GPS first, fallback to planned - driven during job)
    int remaining_km = -1;
    if (snap.navigation_distance_m > 100.0f) {
        remaining_km = std::max(0, static_cast<int>(std::lround(snap.navigation_distance_m / 1000.0f)));
    } else if (snap.job_active && snap.planned_distance_km > 0) {
        const float est_left = static_cast<float>(snap.planned_distance_km) - snap.job_driven_distance_km;
        remaining_km = std::max(0, static_cast<int>(std::lround(est_left)));
    }

    std::string details;
    std::string state;
    std::string small_image = is_ats ? "ats_icon" : "ets2_icon";
    std::string small_text = game_full;
    int64_t start_ts = session_start_epoch_;

    const std::string motion_suffix = snap.is_paused
        ? " (Paused)"
        : (" at " + std::to_string(speed_int) + " km/h");

    if (snap.job_active) {
        const std::string src = snap.origin_city.empty() ? "Origin" : snap.origin_city;
        const std::string dst = snap.destination_city.empty() ? "Destination" : snap.destination_city;
        if (snap.job_start_timestamp_sec > 0) {
            start_ts = snap.job_start_timestamp_sec;
        }

        if (snap.job_category == "coach") {
            details = std::string(kBusIcon) + " " + src + " " + kArrow + " " + dst;
            if (snap.coach_total_passengers > 0) {
                details += " | " + std::to_string(snap.coach_total_passengers) + " Pax" + motion_suffix;
            } else if (!vehicle_label.empty()) {
                details += " | " + vehicle_label + motion_suffix;
            } else {
                details += " |" + motion_suffix;
            }
            small_image = "coach_icon";
            small_text = "ETS2 Coaches";
        } else {
            const char* icon = (snap.job_category == "car") ? kCarIcon : kTruckIcon;
            details = std::string(icon) + " " + src + " " + kArrow + " " + dst;
            if (!vehicle_label.empty()) {
                details += " | " + vehicle_label + motion_suffix;
            } else {
                details += " |" + motion_suffix;
            }
            if (snap.job_category == "car") {
                small_text = "ATS Road Trip";
            }
        }

        state = server_mode;
        if (remaining_km >= 0) {
            state += " | " + std::to_string(remaining_km) + " km left";
        }
        state += fleet_part;
    } else if (snap.is_driving_in_world) {
        const char* icon = (snap.job_category == "coach")
            ? kBusIcon
            : (snap.job_category == "car" ? kCarIcon : kTruckIcon);
        if (!vehicle_label.empty()) {
            details = std::string(icon) + " Freeroam | " + vehicle_label + motion_suffix;
        } else {
            details = std::string(icon) + " Freeroam | " + game_short + motion_suffix;
        }

        state = game_short + " " + kDot + " " + server_mode;
        if (remaining_km >= 0) {
            state += " | " + std::to_string(remaining_km) + " km left";
        }
        state += fleet_part;
    } else {
        details = std::string("In Menu ") + kDot + " " + game_full;
        state = "Nismara Transport";
    }

    nlohmann::json buttons = nlohmann::json::array();
    if (acc.trucky_id > 0) {
        buttons.push_back({
            {"label", "Driver Profile"},
            {"url", "https://transport.nismara.web.id/profile/" + std::to_string(acc.trucky_id)}
        });
    }
    buttons.push_back({
        {"label", "Join Nismara Transport"},
        {"url", "https://link.nismara.web.id/discord"}
    });

    nlohmann::json activity = {
        {"details", NormalizeDiscordField(details, "Driving in " + game_short)},
        {"state", NormalizeDiscordField(state, "Nismara Transport")},
        {"timestamps", {
            {"start", start_ts}
        }},
        {"assets", {
            {"large_image", "nismara_logo"},
            {"large_text", "Nismara Transport"},
            {"small_image", small_image},
            {"small_text", small_text}
        }},
        {"buttons", buttons},
        {"instance", false}
    };

    nlohmann::json frame = {
        {"cmd", "SET_ACTIVITY"},
        {"args", {
            {"pid", static_cast<uint32_t>(GetCurrentProcessId())},
            {"activity", activity}
        }},
        {"nonce", "nsm-" + std::to_string(++nonce_counter_)}
    };

    if (SendFrame(kOpFrame, frame.dump())) {
        DrainPipeInput(0);
        static bool logged_activity_sent = false;
        if (!logged_activity_sent) {
            logged_activity_sent = true;
            Logger::Instance().Info("RPC", "Discord activity sent (SET_ACTIVITY ok)");
        }
    } else {
        static bool logged_send_fail = false;
        if (!logged_send_fail) {
            logged_send_fail = true;
            Logger::Instance().Warn("RPC", "Failed to send Discord activity frame");
        }
    }
}

void DiscordRpc::WorkerLoop() {
    while (!stop_requested_.load()) {
        try {
            UpdateActivity();
        } catch (...) {}

        std::unique_lock<std::mutex> lock(mutex_);
        dirty_ = false;
        cv_.wait_for(lock, std::chrono::seconds(15), [this]() {
            return stop_requested_.load() || dirty_;
        });
    }

    DisconnectPipe(true);
}

} // namespace nismara::core
