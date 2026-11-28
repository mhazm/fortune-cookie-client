#include "core/logger.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "core/config_manager.hpp"
#include "core/telemetry_state.hpp"

namespace nismara::core {

namespace {

constexpr uintmax_t kMaxLogBytes = 5 * 1024 * 1024; // 5 MB rotation threshold

std::string FormatTimestampNow() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm local_tm{};
    localtime_s(&local_tm, &tt);
    char buf[32] = {0};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &local_tm);
    return std::string(buf);
}

std::string FormatTimestampFilename() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm local_tm{};
    localtime_s(&local_tm, &tt);
    char buf[32] = {0};
    std::strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &local_tm);
    return std::string(buf);
}

const char* LevelToTag(LogLevel level) {
    switch (level) {
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
        default:              return "INFO ";
    }
}

const char* ExceptionCodeToName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:         return "EXCEPTION_ACCESS_VIOLATION";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_DATATYPE_MISALIGNMENT:    return "EXCEPTION_DATATYPE_MISALIGNMENT";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:       return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_ILLEGAL_INSTRUCTION:      return "EXCEPTION_ILLEGAL_INSTRUCTION";
        case EXCEPTION_IN_PAGE_ERROR:            return "EXCEPTION_IN_PAGE_ERROR";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:       return "EXCEPTION_INT_DIVIDE_BY_ZERO";
        case EXCEPTION_PRIV_INSTRUCTION:         return "EXCEPTION_PRIV_INSTRUCTION";
        case EXCEPTION_STACK_OVERFLOW:           return "EXCEPTION_STACK_OVERFLOW";
        case 0xE06D7363:                         return "CPP_UNHANDLED_EXCEPTION";
        default:                                 return "UNKNOWN_EXCEPTION";
    }
}

std::string WideToUtf8(const std::wstring& wstr) {
    if (wstr.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

} // namespace

Logger& Logger::Instance() {
    static Logger instance;
    return instance;
}

void Logger::Initialize(const std::string& game_tag) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!game_tag.empty()) {
        game_tag_ = (game_tag == "ats" || game_tag == "amtrucks" || game_tag == "2") ? "ats" : "ets2";
    }
    initialized_ = false;
    EnsureInitializedLocked();
}

void Logger::EnsureInitializedLocked() {
    if (initialized_ && !log_file_path_.empty()) return;

    logs_dir_ = ConfigManager::Instance().GetCompanionLogsDirectory();
    std::error_code ec;
    if (!logs_dir_.empty()) {
        std::filesystem::create_directories(logs_dir_, ec);
    }

    const std::string filename = "plugin_" + game_tag_ + ".log";
    log_file_path_ = logs_dir_ / filename;
    initialized_ = true;
}

void Logger::RotateIfNeededLocked() {
    if (log_file_path_.empty()) return;
    std::error_code ec;
    if (std::filesystem::exists(log_file_path_, ec)) {
        const auto sz = std::filesystem::file_size(log_file_path_, ec);
        if (!ec && sz >= kMaxLogBytes) {
            const auto prev_path = logs_dir_ / ("plugin_" + game_tag_ + ".prev.log");
            std::filesystem::remove(prev_path, ec);
            std::filesystem::rename(log_file_path_, prev_path, ec);
        }
    }
}

void Logger::Log(LogLevel level, const std::string& category, const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    EnsureInitializedLocked();
    if (log_file_path_.empty()) return;

    RotateIfNeededLocked();

    std::ofstream out(log_file_path_, std::ios::out | std::ios::app);
    if (!out.is_open()) return;

    out << FormatTimestampNow() << " [" << LevelToTag(level) << "] [" << category << "] " << message << "\n";
    out.flush();
}

void Logger::Info(const std::string& category, const std::string& message) {
    Log(LogLevel::Info, category, message);
}

void Logger::Warn(const std::string& category, const std::string& message) {
    Log(LogLevel::Warn, category, message);
}

void Logger::Error(const std::string& category, const std::string& message) {
    Log(LogLevel::Error, category, message);
}

void Logger::WriteCrashReport(_EXCEPTION_POINTERS* ex_info) {
    try {
        std::filesystem::path logs_dir = ConfigManager::Instance().GetCompanionLogsDirectory();
        std::error_code ec;
        std::filesystem::create_directories(logs_dir, ec);

        const std::string stamp = FormatTimestampFilename();
        const auto crash_file = logs_dir / ("crash_plugin_" + stamp + ".log");

        DWORD ex_code = 0;
        void* ex_addr = nullptr;
        if (ex_info && ex_info->ExceptionRecord) {
            ex_code = ex_info->ExceptionRecord->ExceptionCode;
            ex_addr = ex_info->ExceptionRecord->ExceptionAddress;
        }

        std::string module_name = "Unknown Module";
        uintptr_t module_offset = 0;
        if (ex_addr) {
            HMODULE fault_mod = nullptr;
            if (GetModuleHandleExW(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCWSTR>(ex_addr),
                    &fault_mod) &&
                fault_mod) {
                wchar_t mod_path[MAX_PATH] = {0};
                if (GetModuleFileNameW(fault_mod, mod_path, MAX_PATH) > 0) {
                    module_name = WideToUtf8(mod_path);
                }
                module_offset = reinterpret_cast<uintptr_t>(ex_addr) - reinterpret_cast<uintptr_t>(fault_mod);
            }
        }

        const auto snap = TelemetryState::Instance().GetSnapshot();
        const auto acc = TelemetryState::Instance().GetDriverAccount();

        std::ostringstream ss;
        ss << "=== NISMARA TRACKER CRASH REPORT ===\n";
        ss << "Timestamp      : " << FormatTimestampNow() << "\n";
        ss << "Plugin Version : " << NISMARA_VERSION << "\n";
        ss << "Game           : " << snap.game_name << " (" << snap.game_id << " v"
           << snap.game_version_major << "." << snap.game_version_minor << ")\n";
        ss << "Server Mode    : " << snap.server_mode << " (" << snap.server_name << ")\n";
        ss << "Driver         : " << acc.name << " (Discord: " << acc.discord_id << ")\n";
        ss << "Exception Code : 0x" << std::hex << std::uppercase << ex_code << std::dec
           << " (" << ExceptionCodeToName(ex_code) << ")\n";
        ss << "Fault Address  : 0x" << std::hex << std::uppercase << reinterpret_cast<uintptr_t>(ex_addr) << std::dec << "\n";
        ss << "Fault Module   : " << module_name << " + 0x" << std::hex << std::uppercase << module_offset << std::dec << "\n";
        ss << "Active Job     : " << (snap.job_active ? ("#" + snap.active_job_db_id + " | " + snap.origin_city + " -> " + snap.destination_city + " | " + snap.cargo_name) : "None") << "\n";
        ss << "Driven Dist Km : " << snap.job_driven_distance_km << "\n";
        ss << "Vehicle        : " << snap.truck_brand << " " << snap.truck_name << " (" << snap.truck_in_game_id << ")\n";
        ss << "====================================\n";

        const std::string report = ss.str();

        std::ofstream out(crash_file, std::ios::out | std::ios::trunc);
        if (out.is_open()) {
            out << report;
            out.flush();
        }

        // Also append summary line into main plugin log
        Error("CRASH", std::string("FATAL ") + ExceptionCodeToName(ex_code) +
                           " in " + module_name + " -> saved " + crash_file.filename().string());
    } catch (...) {}
}

std::filesystem::path Logger::GetLogFilePath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return log_file_path_;
}

} // namespace nismara::core
