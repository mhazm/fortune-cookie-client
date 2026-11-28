#pragma once

#include <filesystem>
#include <mutex>
#include <string>

struct _EXCEPTION_POINTERS;

namespace nismara::core {

enum class LogLevel {
    Info,
    Warn,
    Error,
};

/**
 * @brief Thread-safe, auto-rotating local file logger for NismaraTracker.dll.
 *        Writes TrucksBook-style diagnostic logs to:
 *        %LOCALAPPDATA%\Nismara Companion\logs\plugin_ets2.log (or plugin_ats.log)
 *        and fatal Windows SEH crash reports to crash_plugin_YYYYMMDD_HHMMSS.log.
 */
class Logger {
public:
    static Logger& Instance();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    void Initialize(const std::string& game_tag);
    void Log(LogLevel level, const std::string& category, const std::string& message);
    void Info(const std::string& category, const std::string& message);
    void Warn(const std::string& category, const std::string& message);
    void Error(const std::string& category, const std::string& message);

    /**
     * @brief Writes a structured crash report identifying the faulting module/DLL,
     *        exception code, address offset, and active job state.
     */
    void WriteCrashReport(_EXCEPTION_POINTERS* ex_info);

    std::filesystem::path GetLogFilePath() const;

private:
    Logger() = default;
    ~Logger() = default;

    void EnsureInitializedLocked();
    void RotateIfNeededLocked();

    mutable std::mutex mutex_;
    bool initialized_{false};
    std::string game_tag_{"ets2"};
    std::filesystem::path logs_dir_{};
    std::filesystem::path log_file_path_{};
};

} // namespace nismara::core
