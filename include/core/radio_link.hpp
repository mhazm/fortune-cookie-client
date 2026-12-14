#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nismara::core {

/**
 * @brief Bridge between the in-game plugin and Nismara Companion's radio engine.
 *
 * PTT state and UI changes are written to `radio_command.json`; the Companion
 * writes `radio_state.json` (running, volume, channel, devices, speakers).
 * Both files live in `%LOCALAPPDATA%\Nismara Companion\data\`.
 */
struct RadioStateView {
    bool running{false};
    bool connected{false};
    bool transmitting{false};
    float volume{0.5f};
    std::string channel{};
    std::vector<std::string> speakers{};
    std::string input_device{};
    std::string output_device{};
    std::vector<std::string> input_devices{};
    std::vector<std::string> output_devices{};
};

class RadioLink {
public:
    static RadioLink& Instance();

    RadioLink(const RadioLink&) = delete;
    RadioLink& operator=(const RadioLink&) = delete;

    void Start();
    void Shutdown();

    void SetKeyboardPtt(bool down);
    void SetControllerPtt(bool down);

    // Changes requested by the phone UI, flushed to radio_command.json.
    void SetVolume(float volume);
    void SetChannel(const std::string& channel);
    void SetInputDevice(const std::string& device);
    void SetOutputDevice(const std::string& device);
    void SetRunning(bool running);

    RadioStateView GetState() const;
    bool HasSpeakers() const;

private:
    RadioLink() = default;
    ~RadioLink();

    struct PendingCommand {
        bool has_ptt{false};
        bool ptt{false};
        bool has_volume{false};
        float volume{0.5f};
        bool has_channel{false};
        std::string channel{};
        bool has_input{false};
        std::string input_device{};
        bool has_output{false};
        std::string output_device{};
        bool has_running{false};
        bool running{false};
    };

    void WorkerLoop();
    void FlushCommandIfDirty();
    void ReadStateFileIfChanged();

    std::atomic<bool> running_{false};
    std::atomic<bool> kb_ptt_{false};
    std::atomic<bool> ctrl_ptt_{false};
    std::atomic<bool> last_written_ptt_{false};
    std::atomic<bool> command_dirty_{false};

    std::mutex command_mutex_;
    PendingCommand pending_{};

    mutable std::mutex state_mutex_;
    RadioStateView state_{};

    std::thread worker_;
};

} // namespace nismara::core
