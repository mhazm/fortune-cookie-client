#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace nismara::core {

/**
 * @brief Lightweight native Windows Named Pipe Discord Rich Presence client
 *        (\\.\pipe\discord-ipc-0..9) requiring zero external DLLs and zero server traffic.
 *        Active only while ETS2/ATS is running and `discord_rpc_enabled` is true.
 */
class DiscordRpc {
public:
    static DiscordRpc& Instance();

    DiscordRpc(const DiscordRpc&) = delete;
    DiscordRpc& operator=(const DiscordRpc&) = delete;

    void Initialize();
    void NotifyStateChanged();
    void Shutdown();

private:
    DiscordRpc() = default;
    ~DiscordRpc() { Shutdown(); }

    void WorkerLoop();
    bool ConnectPipe(const std::string& client_id);
    void DisconnectPipe(bool send_clear);
    bool SendFrame(uint32_t opcode, const std::string& json_payload);
    void DrainPipeInput(uint32_t max_wait_ms);
    void UpdateActivity();

    std::mutex mutex_;
    std::condition_variable cv_;
    std::thread worker_{};
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    bool dirty_{false};

    void* pipe_handle_{nullptr};
    std::string connected_client_id_{};
    int64_t session_start_epoch_{0};
    uint64_t nonce_counter_{0};
};

} // namespace nismara::core
