#include "core/storing_link.hpp"

#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/companion_gate.hpp"
#include "core/config_manager.hpp"
#include "core/telemetry_state.hpp"

namespace nismara::core {

namespace {
constexpr const char* kStoringCommandFile = "storing_command.json";
constexpr const char* kStoringStateFile = "storing_state.json";
} // namespace

StoringLink& StoringLink::Instance() {
    static StoringLink instance;
    return instance;
}

StoringLink::~StoringLink() {
    Shutdown();
}

void StoringLink::Start() {
    if (running_.exchange(true)) {
        return;
    }
    worker_ = std::thread(&StoringLink::WorkerLoop, this);
}

void StoringLink::Shutdown() {
    if (!running_.exchange(false)) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
}

void StoringLink::SendCommandJson(const std::string& json_str) {
    try {
        if (!IsCompanionAppRunning()) {
            return;
        }
        auto parsed = nlohmann::json::parse(json_str, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            return;
        }

        const auto snap = TelemetryState::Instance().GetSnapshot();
        const bool is_ats = (snap.game_id == "ats" || snap.game_id == "amtrucks");
        const uint64_t next_seq = seq_.fetch_add(1, std::memory_order_relaxed) + 1;

        parsed["seq"] = next_seq;
        if (!parsed.contains("gameId") || !parsed["gameId"].is_string() ||
            parsed["gameId"].get<std::string>().empty()) {
            parsed["gameId"] = is_ats ? "2" : "1";
        }
        if (!snap.active_profile_dir.empty()) {
            parsed["activeProfileDir"] = snap.active_profile_dir;
        }
        if (snap.job_active && !snap.active_job_db_id.empty()) {
            parsed["activeJobId"] = snap.active_job_db_id;
        }

        std::lock_guard<std::mutex> lock(cmd_mutex_);
        if (pending_commands_.size() >= 8) {
            pending_commands_.pop_front();
        }
        pending_commands_.push_back(parsed.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    } catch (...) {}
}

nlohmann::json StoringLink::GetStateJson() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return state_json_;
}

void StoringLink::FlushNextCommand() {
    std::string payload;
    {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        if (pending_commands_.empty()) {
            return;
        }
        payload = std::move(pending_commands_.front());
        pending_commands_.pop_front();
    }

    const auto dir = ConfigManager::Instance().GetCompanionDataDirectory();
    if (dir.empty()) {
        return;
    }
    const auto path = dir / kStoringCommandFile;
    const auto tmp_path = dir / (std::string(kStoringCommandFile) + ".tmp");

    {
        std::ofstream out(tmp_path, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!out.is_open()) {
            return;
        }
        out << payload;
    }
    MoveFileExW(tmp_path.wstring().c_str(), path.wstring().c_str(), MOVEFILE_REPLACE_EXISTING);
}

void StoringLink::ReadStateFileIfChanged() {
    static std::filesystem::file_time_type last_time{};
    static std::uintmax_t last_size = 0;

    const auto dir = ConfigManager::Instance().GetCompanionDataDirectory();
    if (dir.empty()) {
        return;
    }
    const auto path = dir / kStoringStateFile;

    std::error_code ec;
    const auto time = std::filesystem::last_write_time(path, ec);
    if (ec) {
        return;
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return;
    }
    if (time == last_time && size == last_size) {
        return;
    }
    last_time = time;
    last_size = size;

    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        return;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    auto parsed = nlohmann::json::parse(ss.str(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return;
    }

    std::lock_guard<std::mutex> lock(state_mutex_);
    state_json_ = std::move(parsed);
}

void StoringLink::WorkerLoop() {
    try {
        while (running_.load(std::memory_order_relaxed)) {
            if (IsCompanionAppRunning()) {
                FlushNextCommand();
                ReadStateFileIfChanged();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
    } catch (...) {}
}

} // namespace nismara::core
