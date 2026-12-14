#include "core/radio_link.hpp"

#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "json.hpp"

#include "core/config_manager.hpp"

namespace nismara::core {

namespace {
constexpr const char* kCommandFile = "radio_command.json";
constexpr const char* kStateFile = "radio_state.json";
} // namespace

RadioLink& RadioLink::Instance() {
    static RadioLink instance;
    return instance;
}

RadioLink::~RadioLink() {
    Shutdown();
}

void RadioLink::Start() {
    if (running_.exchange(true)) {
        return;
    }
    worker_ = std::thread(&RadioLink::WorkerLoop, this);
}

void RadioLink::Shutdown() {
    if (!running_.exchange(false)) {
        return;
    }

    // Make sure the Companion sees a clean final state (PTT released, radio off)
    // before this bridge thread stops.
    kb_ptt_.store(false, std::memory_order_relaxed);
    ctrl_ptt_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(command_mutex_);
        pending_.has_running = true;
        pending_.running = false;
    }
    command_dirty_.store(true, std::memory_order_relaxed);
    FlushCommandIfDirty();

    if (worker_.joinable()) {
        worker_.join();
    }
}

void RadioLink::SetKeyboardPtt(bool down) {
    kb_ptt_.store(down, std::memory_order_relaxed);
}

void RadioLink::SetControllerPtt(bool down) {
    ctrl_ptt_.store(down, std::memory_order_relaxed);
}

void RadioLink::SetVolume(float volume) {
    std::lock_guard<std::mutex> lock(command_mutex_);
    pending_.has_volume = true;
    pending_.volume = volume;
    command_dirty_.store(true, std::memory_order_relaxed);
}

void RadioLink::SetChannel(const std::string& channel) {
    std::lock_guard<std::mutex> lock(command_mutex_);
    pending_.has_channel = true;
    pending_.channel = channel;
    command_dirty_.store(true, std::memory_order_relaxed);
}

void RadioLink::SetInputDevice(const std::string& device) {
    std::lock_guard<std::mutex> lock(command_mutex_);
    pending_.has_input = true;
    pending_.input_device = device;
    command_dirty_.store(true, std::memory_order_relaxed);
}

void RadioLink::SetOutputDevice(const std::string& device) {
    std::lock_guard<std::mutex> lock(command_mutex_);
    pending_.has_output = true;
    pending_.output_device = device;
    command_dirty_.store(true, std::memory_order_relaxed);
}

void RadioLink::SetRunning(bool running) {
    std::lock_guard<std::mutex> lock(command_mutex_);
    pending_.has_running = true;
    pending_.running = running;
    command_dirty_.store(true, std::memory_order_relaxed);
}

RadioStateView RadioLink::GetState() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return state_;
}

bool RadioLink::HasSpeakers() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return !state_.speakers.empty();
}
void RadioLink::FlushCommandIfDirty() {
    const bool ptt = kb_ptt_.load(std::memory_order_relaxed) ||
                     ctrl_ptt_.load(std::memory_order_relaxed);
    const bool ptt_changed = ptt != last_written_ptt_.load(std::memory_order_relaxed);
    const bool dirty = command_dirty_.exchange(false, std::memory_order_relaxed);
    if (!ptt_changed && !dirty) {
        return;
    }

    PendingCommand pending;
    {
        std::lock_guard<std::mutex> lock(command_mutex_);
        pending = pending_;
        pending_ = PendingCommand{};
    }

    const auto dir = ConfigManager::Instance().GetCompanionDataDirectory();
    if (dir.empty()) {
        return;
    }
    const auto path = dir / kCommandFile;

    nlohmann::json payload = nlohmann::json::object();
    {
        std::ifstream in(path);
        if (in.is_open()) {
            std::stringstream ss;
            ss << in.rdbuf();
            auto parsed = nlohmann::json::parse(ss.str(), nullptr, false);
            if (!parsed.is_discarded() && parsed.is_object()) {
                payload = parsed;
            }
        }
    }

    if (ptt_changed) {
        payload["pttDown"] = ptt;
    }
    if (pending.has_volume) payload["volume"] = pending.volume;
    if (pending.has_channel) payload["channel"] = pending.channel;
    if (pending.has_input) payload["inputDevice"] = pending.input_device;
    if (pending.has_output) payload["outputDevice"] = pending.output_device;
    if (pending.has_running) payload["running"] = pending.running;

    const std::string text = payload.dump();
    const std::string tmp_path = path.string() + ".tmp";
    {
        std::ofstream out(tmp_path, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!out.is_open()) {
            return;
        }
        out << text;
    }
    if (MoveFileExW(
            std::filesystem::path(tmp_path).wstring().c_str(),
            path.wstring().c_str(),
            MOVEFILE_REPLACE_EXISTING)) {
        last_written_ptt_.store(ptt, std::memory_order_relaxed);
    }
}

void RadioLink::ReadStateFileIfChanged() {
    static std::filesystem::file_time_type last_time{};
    static std::uintmax_t last_size = 0;

    const auto dir = ConfigManager::Instance().GetCompanionDataDirectory();
    if (dir.empty()) {
        return;
    }
    const auto path = dir / kStateFile;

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

    std::ifstream in(path);
    if (!in.is_open()) {
        return;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    const auto parsed = nlohmann::json::parse(ss.str(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return;
    }

    RadioStateView view;
    view.running = parsed.value("running", false);
    view.connected = parsed.value("connected", false);
    view.transmitting = parsed.value("transmitting", false);
    view.volume = parsed.value("volume", 0.5f);
    view.channel = parsed.value("channel", "");
    if (parsed.contains("speakers") && parsed["speakers"].is_array()) {
        view.speakers.clear();
        for (const auto& speaker : parsed["speakers"]) {
            if (speaker.is_string()) {
                view.speakers.push_back(speaker.get<std::string>());
            }
        }
    }
    view.input_device = parsed.value("inputDevice", "");
    view.output_device = parsed.value("outputDevice", "");
    for (const char* key : {"inputDevices", "outputDevices"}) {
        auto& target = std::string(key) == "inputDevices" ? view.input_devices : view.output_devices;
        target.clear();
        if (parsed.contains(key) && parsed[key].is_array()) {
            for (const auto& item : parsed[key]) {
                if (item.is_string()) {
                    target.push_back(item.get<std::string>());
                }
            }
        }
    }

    std::lock_guard<std::mutex> lock(state_mutex_);
    state_ = view;
}

void RadioLink::WorkerLoop() {
    while (running_.load(std::memory_order_relaxed)) {
        FlushCommandIfDirty();
        ReadStateFileIfChanged();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

} // namespace nismara::core
