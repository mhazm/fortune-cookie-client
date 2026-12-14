#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "json.hpp"

namespace nismara::core {

/**
 * @brief IPC bridge between the in-game Companion Phone Storing app and
 *        Nismara Companion's Rust Storing dispatcher & signed API client.
 *
 * Commands are written atomically to `storing_command.json` and state updates
 * are read lazily (mtime/size change detection) from `storing_state.json` inside
 * `%LOCALAPPDATA%\Nismara Companion\data\`.
 */
class StoringLink {
public:
    static StoringLink& Instance();

    StoringLink(const StoringLink&) = delete;
    StoringLink& operator=(const StoringLink&) = delete;

    void Start();
    void Shutdown();

    /**
     * @brief Queues a JSON command from Phone UI, automatically attaching `seq`,
     *        active `gameId`, `activeProfileDir`, and `activeJobId`.
     */
    void SendCommandJson(const std::string& json_str);

    /**
     * @brief Returns the latest cached `storing_state.json` object (thread-safe).
     */
    nlohmann::json GetStateJson() const;

private:
    StoringLink() = default;
    ~StoringLink();

    void WorkerLoop();
    void FlushNextCommand();
    void ReadStateFileIfChanged();

    std::atomic<bool> running_{false};
    std::atomic<uint64_t> seq_{0};

    std::mutex cmd_mutex_;
    std::deque<std::string> pending_commands_;

    mutable std::mutex state_mutex_;
    nlohmann::json state_json_ = nlohmann::json::object();

    std::thread worker_;
};

} // namespace nismara::core
