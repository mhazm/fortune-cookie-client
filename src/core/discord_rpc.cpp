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

#include "core/config_manager.hpp"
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

    if (!cfg.discord_rpc_enabled || acc.discord_rpc_client_id.empty()) {
        DisconnectPipe(true);
        return;
    }

    if (!ConnectPipe(acc.discord_rpc_client_id)) {
        return;
    }

    const bool is_ats = (snap.game_id == "ats" || snap.game_id == "amtrucks");
    const std::string game_short = is_ats ? "ATS" : "ETS2";
    const std::string game_full = is_ats ? "American Truck Simulator" : "Euro Truck Simulator 2";
    const std::string server_mode = snap.server_mode.empty() ? "Singleplayer" : snap.server_mode;
    const int speed_int = std::max(0, static_cast<int>(std::lround(snap.speed_kmh)));

    std::string fleet_part;
    if (acc.active_fleet_index >= 0 && acc.active_fleet_index < static_cast<int>(acc.fleets.size())) {
        const auto& fl = acc.fleets[acc.active_fleet_index];
        if (!fl.fleet_number.empty()) {
            fleet_part = " • " + fl.fleet_number;
        }
    }

    std::string details;
    std::string state;
    std::string small_image = is_ats ? "ats_icon" : "ets2_icon";
    std::string small_text = game_full;
    int64_t start_ts = session_start_epoch_;

    if (snap.job_active) {
        const std::string src = snap.origin_city.empty() ? "Origin" : snap.origin_city;
        const std::string dst = snap.destination_city.empty() ? "Destination" : snap.destination_city;
        if (snap.job_start_timestamp_sec > 0) {
            start_ts = snap.job_start_timestamp_sec;
        }

        if (snap.job_category == "coach") {
            details = "Coach • " + src + " -> " + dst;
            if (snap.coach_total_passengers > 0) {
                details += " (" + std::to_string(snap.coach_total_passengers) + " Pax)";
            }
            small_image = "coach_icon";
            small_text = "ETS2 Coaches";
        } else {
            details = src + " -> " + dst;
            if (!snap.cargo_name.empty()) {
                details += " • " + snap.cargo_name;
                const int tons = static_cast<int>(std::lround(snap.cargo_mass_kg / 1000.0f));
                if (tons > 0) {
                    details += " (" + std::to_string(tons) + "t)";
                }
            }
        }

        state = game_short + " • " + server_mode + fleet_part;
        if (snap.is_paused) {
            state += " • Paused";
        } else {
            state += " • " + std::to_string(speed_int) + " km/h";
        }
    } else if (snap.is_driving_in_world) {
        std::string truck_label = snap.truck_brand;
        if (!snap.truck_name.empty()) {
            truck_label = truck_label.empty() ? snap.truck_name : (truck_label + " " + snap.truck_name);
        }
        details = truck_label.empty() ? ("Freeroam • " + game_full) : ("Freeroam • " + truck_label);
        state = game_short + " • " + server_mode + fleet_part;
        if (snap.is_paused) {
            state += " • Paused";
        } else {
            state += " • " + std::to_string(speed_int) + " km/h";
        }
    } else {
        details = "In Menu • " + game_full;
        state = "Nismara Transport VTC";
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
        {"state", NormalizeDiscordField(state, "Nismara Transport VTC")},
        {"timestamps", {
            {"start", start_ts}
        }},
        {"assets", {
            {"large_image", "nismara_logo"},
            {"large_text", "Nismara Transport VTC"},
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
