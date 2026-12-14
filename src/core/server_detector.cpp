#include "core/server_detector.hpp"
#include "core/companion_gate.hpp"
#include "core/config_manager.hpp"
#include "core/logger.hpp"
#include "core/telemetry_state.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

namespace nismara::core {

namespace {

std::string WideToUtf8(const std::wstring& wstr) {
    if (wstr.empty()) {
        return {};
    }
    const int size_needed = WideCharToMultiByte(
        CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), nullptr, 0, nullptr, nullptr);
    if (size_needed <= 0) {
        return {};
    }
    std::string result(static_cast<size_t>(size_needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), result.data(), size_needed, nullptr, nullptr);
    return result;
}

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string TrimWhitespace(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

std::string ReadFileTailShared(const std::filesystem::path& path, size_t max_bytes = 49152) {
    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return {};
    }

    LARGE_INTEGER file_size{};
    if (!GetFileSizeEx(hFile, &file_size) || file_size.QuadPart <= 0) {
        CloseHandle(hFile);
        return {};
    }

    const LONGLONG total_size = file_size.QuadPart;
    const LONGLONG read_size = (total_size > static_cast<LONGLONG>(max_bytes))
                                   ? static_cast<LONGLONG>(max_bytes)
                                   : total_size;
    LARGE_INTEGER seek_pos{};
    seek_pos.QuadPart = total_size - read_size;
    SetFilePointerEx(hFile, seek_pos, nullptr, FILE_BEGIN);

    std::string buffer(static_cast<size_t>(read_size), '\0');
    DWORD bytes_read = 0;
    ReadFile(hFile, buffer.data(), static_cast<DWORD>(read_size), &bytes_read, nullptr);
    CloseHandle(hFile);

    buffer.resize(bytes_read);
    return buffer;
}

bool IsStandardIgnoredModule(const std::string& lower_name, const std::string& lower_path) {
    if (lower_path.find("\\windows\\") != std::string::npos) {
        return true;
    }
    static const char* kStandardModules[] = {
        "eurotrucks2.exe",
        "amtrucks.exe",
        "nismaratracker.dll",
        "fmod.dll",
        "fmodstudio.dll",
        "steam_api64.dll",
        "d3dcompiler_47.dll",
        "tobii.gameintegration.x64.dll",
        "tobii_gameintegration_x64.dll",
        "gameoverlayrenderer64.dll",
        "steamclient64.dll",
        "tier0_s64.dll",
        "vstdlib_s64.dll",
        "vulkan-1.dll",
        "dxgi.dll",
        "d3d11.dll",
        "dstorage.dll",
        "dstoragecore.dll",
        "hidapi.dll",
        "thrustmaster_bridge_x64.dll"
    };
    for (const char* std_mod : kStandardModules) {
        if (lower_name == std_mod) {
            return true;
        }
    }
    return false;
}

struct NetworkInspectResult {
    int game_tcp_established{0};
    int game_udp_sockets{0};
    std::string remote_endpoints{};
    std::string summary{};
};

uint16_t ExtractPortFromUrl(const std::string& url) {
    const auto scheme_pos = url.find("://");
    const size_t host_start = (scheme_pos == std::string::npos) ? 0 : scheme_pos + 3;
    const size_t path_start = url.find('/', host_start);
    const std::string authority = (path_start == std::string::npos)
                                      ? url.substr(host_start)
                                      : url.substr(host_start, path_start - host_start);
    const auto colon = authority.rfind(':');
    if (colon != std::string::npos && colon + 1 < authority.size()) {
        try {
            const int p = std::stoi(authority.substr(colon + 1));
            if (p > 0 && p <= 65535) {
                return static_cast<uint16_t>(p);
            }
        } catch (...) {
        }
    }
    return 0;
}

NetworkInspectResult InspectProcessNetworkSockets() {
    NetworkInspectResult res{};
    const DWORD current_pid = GetCurrentProcessId();
    std::vector<std::string> endpoints;
    const uint16_t custom_api_port = ExtractPortFromUrl(ConfigManager::Instance().GetConfig().api_base_url);

    // 1. Inspect IPv4 TCP Table for current game process
    DWORD tcp_size = 0;
    GetExtendedTcpTable(nullptr, &tcp_size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
    if (tcp_size > 0) {
        std::vector<BYTE> tcp_buf(tcp_size);
        if (GetExtendedTcpTable(tcp_buf.data(), &tcp_size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0) == NO_ERROR) {
            auto* table = reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(tcp_buf.data());
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                const auto& row = table->table[i];
                if (row.dwOwningPid != current_pid || row.dwState != MIB_TCP_STATE_ESTAB) {
                    continue;
                }
                const uint32_t remote_ip_host = ntohl(row.dwRemoteAddr);
                const uint16_t remote_port = ntohs(static_cast<u_short>(row.dwRemotePort));
                // Ignore loopback (127.x.x.x), 0.0.0.0, standard HTTP/HTTPS web calls (80, 443, 3000, 3100),
                // and the configured 24/7 Nismara Tracker Server port.
                if (remote_ip_host == 0 || (remote_ip_host >> 24) == 127 ||
                    remote_port == 80 || remote_port == 443 || remote_port == 3000 ||
                    remote_port == 3100 || (custom_api_port != 0 && remote_port == custom_api_port)) {
                    continue;
                }

                ++res.game_tcp_established;
                if (endpoints.size() < 2) {
                    IN_ADDR addr{};
                    addr.S_un.S_addr = row.dwRemoteAddr;
                    char ip_str[INET_ADDRSTRLEN] = {0};
                    inet_ntop(AF_INET, &addr, ip_str, sizeof(ip_str));
                    char ep[64];
                    std::snprintf(ep, sizeof(ep), "%s:%u", ip_str, static_cast<unsigned>(remote_port));
                    endpoints.emplace_back(ep);
                }
            }
        }
    }

    // 2. Inspect IPv4 UDP Table for current game process
    DWORD udp_size = 0;
    GetExtendedUdpTable(nullptr, &udp_size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0);
    if (udp_size > 0) {
        std::vector<BYTE> udp_buf(udp_size);
        if (GetExtendedUdpTable(udp_buf.data(), &udp_size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) == NO_ERROR) {
            auto* table = reinterpret_cast<MIB_UDPTABLE_OWNER_PID*>(udp_buf.data());
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                const auto& row = table->table[i];
                if (row.dwOwningPid != current_pid) {
                    continue;
                }
                const uint16_t local_port = ntohs(static_cast<u_short>(row.dwLocalPort));
                if (local_port > 0) {
                    ++res.game_udp_sockets;
                }
            }
        }
    }

    char sum_buf[128];
    if (!endpoints.empty()) {
        std::string ep_joined = endpoints[0];
        if (endpoints.size() > 1) {
            ep_joined += ", " + endpoints[1];
        }
        res.remote_endpoints = ep_joined;
        std::snprintf(
            sum_buf,
            sizeof(sum_buf),
            "TCP: %d (%s) | UDP: %d",
            res.game_tcp_established,
            ep_joined.c_str(),
            res.game_udp_sockets);
    } else {
        std::snprintf(
            sum_buf,
            sizeof(sum_buf),
            "Game TCP: %d | Active UDP Ports: %d",
            res.game_tcp_established,
            res.game_udp_sockets);
    }
    res.summary = sum_buf;
    return res;
}

} // namespace

ServerDetector& ServerDetector::Instance() {
    static ServerDetector instance;
    return instance;
}

void ServerDetector::Initialize() {
    if (running_.exchange(true)) {
        return;
    }
    worker_thread_ = std::thread(&ServerDetector::WorkerLoop, this);
}

void ServerDetector::Shutdown() {
    if (!running_.exchange(false)) {
        return;
    }
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
}

void ServerDetector::RequestImmediateScan() {
    force_scan_.store(true);
}

void ServerDetector::WorkerLoop() {
    try {
        PerformScan();

        int elapsed_ticks = 0;
        while (running_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            if (!running_.load()) {
                break;
            }
            ++elapsed_ticks;
            if (force_scan_.exchange(false) || elapsed_ticks >= 10) { // Every 2.5 seconds
                elapsed_ticks = 0;
                try {
                    PerformScan();
                } catch (...) {}
            }
        }
    } catch (...) {}
}

void ServerDetector::PerformScan() {
    if (!IsCompanionAppRunning()) {
        return;
    }
    bool has_truckersmp_dll = false;
    bool has_haulmp_dll = false;
    bool has_steam_net_dll = false;
    std::string detected_tmp_dll_name{};
    std::string detected_haulmp_dll_name{};
    std::vector<std::string> custom_modules;

    // 1. Scan Loaded Process Modules (DLLs) — Most Authoritative In-Process Signal
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (hSnap != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        if (Module32FirstW(hSnap, &me)) {
            do {
                const std::string mod_name = WideToUtf8(me.szModule);
                const std::string mod_path = WideToUtf8(me.szExePath);
                const std::string lower_name = ToLowerAscii(mod_name);
                const std::string lower_path = ToLowerAscii(mod_path);

                // TruckersMP injects core_ets2mp.dll or core_atsmp.dll from TruckersMP directory
                if (lower_name.find("core_ets2mp") != std::string::npos ||
                    lower_name.find("core_atsmp") != std::string::npos ||
                    lower_path.find("\\truckersmp\\") != std::string::npos ||
                    lower_path.find("\\ets2mp\\") != std::string::npos ||
                    lower_path.find("\\atsmp\\") != std::string::npos) {
                    has_truckersmp_dll = true;
                    detected_tmp_dll_name = mod_name;
                }

                // HaulMP injects haulmp_stub.dll (from AppData\Local\HaulMP) and haulmp-telemetry.dll
                if (lower_name == "haulmp_stub.dll" ||
                    lower_name.find("haulmp") != std::string::npos ||
                    lower_path.find("\\haulmp\\") != std::string::npos) {
                    has_haulmp_dll = true;
                    if (detected_haulmp_dll_name.empty() || lower_name == "haulmp_stub.dll") {
                        detected_haulmp_dll_name = mod_name;
                    }
                }

                if (lower_name == "steamnetworkingsockets.dll") {
                    has_steam_net_dll = true;
                }

                if (!IsStandardIgnoredModule(lower_name, lower_path)) {
                    custom_modules.push_back(mod_name);
                }
            } while (Module32NextW(hSnap, &me));
        }
        CloseHandle(hSnap);
    }

    // 2. Inspect Process Command Line
    const wchar_t* raw_cmd = GetCommandLineW();
    const std::string cmdline = (raw_cmd != nullptr) ? WideToUtf8(raw_cmd) : "";
    const std::string lower_cmd = ToLowerAscii(cmdline);

    const bool cmd_has_truckersmp =
        (lower_cmd.find("truckersmp") != std::string::npos ||
         lower_cmd.find("ets2mp") != std::string::npos ||
         lower_cmd.find("atsmp") != std::string::npos);
    const bool cmd_has_haulmp =
        (lower_cmd.find("haulmp") != std::string::npos);

    // 3. Inspect Game Log (`game.log.txt`)
    // IMPORTANT: Avoid false positives like `[TRUCKY] Is TruckersMP: 0`!
    const auto snap = TelemetryState::Instance().GetSnapshot();
    const bool is_ats = (snap.game_id == "ats");

    wchar_t docs_w[MAX_PATH] = {0};
    std::filesystem::path docs_dir;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docs_w))) {
        docs_dir = docs_w;
    }

    std::filesystem::path game_log_path =
        ConfigManager::Instance().GetGameUserDataDirectory() / L"game.log.txt";
    std::error_code log_ec;
    if ((game_log_path.empty() || !std::filesystem::exists(game_log_path, log_ec)) && !docs_dir.empty()) {
        game_log_path = docs_dir /
                        (is_ats ? L"American Truck Simulator" : L"Euro Truck Simulator 2") /
                        L"game.log.txt";
    }

    bool convoy_session_active = false;
    bool log_mounts_haulmp = false;
    bool log_trucky_says_tmp = false;
    std::string last_mp_log_line = "No [mp] log entry found";

    if (!game_log_path.empty()) {
        const std::string log_tail = ReadFileTailShared(game_log_path, 524288);
        if (!log_tail.empty()) {
            std::istringstream iss(log_tail);
            std::string line;
            std::vector<std::string> lines;
            while (std::getline(iss, line)) {
                lines.push_back(TrimWhitespace(line));
            }

            bool decided_convoy_state = false;

            for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
                if (it->empty()) {
                    continue;
                }
                const std::string low = ToLowerAscii(*it);

                // Check HaulMP specific archive mounts or localization modules in game.log.txt
                if (low.find("local_module.haulmp.sii") != std::string::npos ||
                    low.find("haulmp_ui.scs") != std::string::npos ||
                    low.find("haulmp_cb99.scs") != std::string::npos ||
                    low.find("/haulmp/skins/") != std::string::npos) {
                    log_mounts_haulmp = true;
                    if (last_mp_log_line == "No [mp] log entry found") {
                        last_mp_log_line = *it;
                    }
                }

                // Check Trucky explicit flag ONLY if it says `: 1` (never `: 0`!)
                if (low.find("[trucky] is truckersmp: 1") != std::string::npos) {
                    log_trucky_says_tmp = true;
                }

                // Check SCS Official Convoy `[mp]` log entries (never use [bullet]/[physx] Starting server,
                // because the local physics server always runs in Singleplayer too!)
                if (low.find("[mp]") != std::string::npos) {
                    if (last_mp_log_line == "No [mp] log entry found") {
                        last_mp_log_line = *it;
                    }
                    if (!decided_convoy_state) {
                        if (low.find("session ended") != std::string::npos ||
                            low.find("session closed") != std::string::npos ||
                            low.find("session closing") != std::string::npos ||
                            low.find("session closure") != std::string::npos ||
                            low.find("connection closed") != std::string::npos ||
                            low.find("disconnected") != std::string::npos ||
                            low.find("leaving") != std::string::npos ||
                            low.find("shutdown") != std::string::npos ||
                            low.find("closed") != std::string::npos ||
                            low.find("left") != std::string::npos ||
                            low.find("failed") != std::string::npos) {
                            convoy_session_active = false;
                            decided_convoy_state = true;
                        } else if (low.find("session running") != std::string::npos ||
                                   low.find("session started") != std::string::npos ||
                                   low.find("session created") != std::string::npos ||
                                   low.find("connected") != std::string::npos ||
                                   low.find("joining") != std::string::npos ||
                                   low.find("lobby") != std::string::npos ||
                                   low.find("host") != std::string::npos ||
                                   low.find("player") != std::string::npos) {
                            convoy_session_active = true;
                            decided_convoy_state = true;
                        }
                    }
                }
            }
        }
    }

    // 4. Inspect Active Process TCP/UDP Sockets
    const NetworkInspectResult net_info = InspectProcessNetworkSockets();

    // 5. Read TruckersMP Server Name ONLY when TruckersMP DLL is actually loaded in this process!
    // Prefer `chat_*` logs because TruckersMP writes `[Global] [hh:mm:ss] Connecting to Simulation 1 server...`
    // in `chat_YYYY_MM_DD_log.txt`, while `client_*` only logs raw IP:port and `log_spawning_*` has no server name.
    std::string tmp_server_name{};
    if ((has_truckersmp_dll || cmd_has_truckersmp || log_trucky_says_tmp) && !docs_dir.empty()) {
        const std::filesystem::path tmp_log_dir = docs_dir / (is_ats ? L"ATSMP" : L"ETS2MP") / L"logs";
        std::error_code ec;
        if (std::filesystem::exists(tmp_log_dir, ec)) {
            std::filesystem::path newest_chat_log;
            std::filesystem::file_time_type newest_chat_time{};
            std::filesystem::path newest_any_txt;
            std::filesystem::file_time_type newest_any_time{};
            for (const auto& entry : std::filesystem::directory_iterator(tmp_log_dir, ec)) {
                if (!entry.is_regular_file()) {
                    continue;
                }
                const std::string fname_low = ToLowerAscii(WideToUtf8(entry.path().filename().wstring()));
                const auto ftime = entry.last_write_time(ec);
                if (fname_low.rfind("chat_", 0) == 0) {
                    if (newest_chat_log.empty() || ftime > newest_chat_time) {
                        newest_chat_time = ftime;
                        newest_chat_log = entry.path();
                    }
                } else if (fname_low.size() >= 4 && fname_low.compare(fname_low.size() - 4, 4, ".txt") == 0) {
                    if (newest_any_txt.empty() || ftime > newest_any_time) {
                        newest_any_time = ftime;
                        newest_any_txt = entry.path();
                    }
                }
            }

            const std::filesystem::path target_log = !newest_chat_log.empty() ? newest_chat_log : newest_any_txt;
            if (!target_log.empty()) {
                const std::string tmp_tail = ReadFileTailShared(target_log, 32768);
                std::istringstream iss(tmp_tail);
                std::string line;
                while (std::getline(iss, line)) {
                    const std::string trimmed = TrimWhitespace(line);
                    const std::string low = ToLowerAscii(trimmed);

                    size_t pos = low.find("connecting to ");
                    size_t prefix_len = 14;
                    if (pos == std::string::npos) {
                        pos = low.find("connected to ");
                        prefix_len = 13;
                    }
                    if (pos == std::string::npos) {
                        continue;
                    }

                    std::string extracted = TrimWhitespace(trimmed.substr(pos + prefix_len));
                    // Strip trailing dots/ellipsis (e.g. "Simulation 1 server...")
                    while (!extracted.empty() && (extracted.back() == '.' || extracted.back() == ' ')) {
                        extracted.pop_back();
                    }
                    // Strip trailing " server" suffix (case-insensitive)
                    const std::string ext_low = ToLowerAscii(extracted);
                    if (ext_low.size() > 7 && ext_low.compare(ext_low.size() - 7, 7, " server") == 0) {
                        extracted = TrimWhitespace(extracted.substr(0, extracted.size() - 7));
                    }

                    const std::string final_low = ToLowerAscii(extracted);
                    // Ignore raw IP:port endpoints (e.g. "51.210.228.154:42703") or generic SDK lines ("a truckersmp")
                    const bool looks_like_ip_port =
                        !extracted.empty() &&
                        std::isdigit(static_cast<unsigned char>(extracted[0])) &&
                        extracted.find(':') != std::string::npos &&
                        extracted.find('.') != std::string::npos;

                    if (!extracted.empty() &&
                        !looks_like_ip_port &&
                        final_low != "a truckersmp" &&
                        final_low != "truckersmp" &&
                        final_low != "server") {
                        tmp_server_name = extracted;
                    }
                }
            }
        }
    }

    // 6. Authoritative Priority Classification:
    //    Priority 1: HaulMP (haulmp_stub.dll / haulmp_ui.scs mounted)
    //    Priority 2: TruckersMP (core_ets2mp.dll / core_atsmp.dll)
    //    Priority 3: SCS Official Convoy (explicit `[MP]` session in game.log.txt)
    //    Priority 4: Singleplayer
    std::string final_mode = "Singleplayer";
    std::string final_name{};
    std::string final_source = "No Multiplayer Hooks Active";

    if (has_haulmp_dll || cmd_has_haulmp || log_mounts_haulmp) {
        final_mode = "HaulMP";
        final_name.clear(); // Resolved cleanly to "Europe 1" / "Traffic 1" / "Events" by tracker server
        if (has_haulmp_dll) {
            final_source = "DLL Injected: " + detected_haulmp_dll_name;
        } else if (log_mounts_haulmp) {
            final_source = "Mounted: haulmp_ui.scs / haulmp.sii";
        } else {
            final_source = "Launch Args (HaulMP)";
        }
    } else if (has_truckersmp_dll || cmd_has_truckersmp || log_trucky_says_tmp) {
        final_mode = "TruckersMP";
        final_name =
            (tmp_server_name == "TruckersMP Server" || tmp_server_name == "TruckersMP Network")
                ? ""
                : tmp_server_name;
        if (has_truckersmp_dll) {
            final_source = "DLL Injected: " + detected_tmp_dll_name;
        } else {
            final_source = "TruckersMP Client Hook";
        }
    } else if (convoy_session_active) {
        final_mode = "SCS Convoy";
        final_name.clear();
        final_source = "game.log [mp] Session";
    }

    // Format Custom Modules list for the Debug Widget
    std::string modules_str;
    if (custom_modules.empty()) {
        modules_str = "None (Clean Vanilla Process)";
    } else {
        for (size_t i = 0; i < custom_modules.size(); ++i) {
            if (i > 0) {
                modules_str += ", ";
            }
            modules_str += custom_modules[i];
        }
    }

    static std::string last_logged_mode_key;
    const std::string mode_key = final_mode + "|" + final_source;
    if (mode_key != last_logged_mode_key) {
        last_logged_mode_key = mode_key;
        Logger::Instance().Info(
            "SERVER",
            "Detected mode: " + final_mode + " | Name: " + final_name + " | Source: " + final_source);
    }

    TelemetryState::Instance().Write([&](TelemetrySnapshot& s) {
        s.server_mode = final_mode;
        s.server_name = final_name;
        s.server_detect_source = final_source;
        s.server_debug_modules = modules_str;
        s.server_debug_net_summary = net_info.summary;
        s.server_debug_last_log = last_mp_log_line;
        s.server_debug_cmdline = cmdline;
    });
}

} // namespace nismara::core
