#include "core/profile_validator.hpp"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

namespace nismara::core {

namespace {

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string ReadFileShared(const std::filesystem::path& path, size_t max_bytes = 2097152) { // up to 2MB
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

    LARGE_INTEGER fileSize;
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart <= 0) {
        CloseHandle(hFile);
        return {};
    }

    size_t bytesToRead = static_cast<size_t>(fileSize.QuadPart);
    if (bytesToRead > max_bytes) {
        bytesToRead = max_bytes;
        // Seek to the last max_bytes of the file to capture recent profile load events
        LARGE_INTEGER seekPos;
        seekPos.QuadPart = fileSize.QuadPart - static_cast<LONGLONG>(max_bytes);
        SetFilePointerEx(hFile, seekPos, nullptr, FILE_BEGIN);
    }

    std::string buffer(bytesToRead, '\0');
    DWORD bytesRead = 0;
    if (!ReadFile(hFile, buffer.data(), static_cast<DWORD>(bytesToRead), &bytesRead, nullptr)) {
        CloseHandle(hFile);
        return {};
    }
    CloseHandle(hFile);

    buffer.resize(bytesRead);
    return buffer;
}

void ApplyCvarValue(const std::string& varName, const std::string& varValue, HardcoreProfileStatus& status) {
    try {
        if (varName == "g_traffic") {
            status.traffic_val = std::stof(varValue);
            status.traffic_ok = (status.traffic_val >= 1.0f);
        } else if (varName == "g_fatigue") {
            status.fatigue_val = std::stoi(varValue);
            status.fatigue_ok = (status.fatigue_val == 1);
        } else if (varName == "g_police") {
            status.police_val = std::stoi(varValue);
            status.police_ok = (status.police_val == 1);
        } else if (varName == "g_parking_difficulty") {
            status.parking_val = std::stoi(varValue);
            status.parking_ok = (status.parking_val == 2); // 2 = Skilled Parking
        } else if (varName == "g_road_events") {
            status.road_events_val = std::stof(varValue);
            status.road_events_ok = (status.road_events_val >= 0.10f);
        } else if (varName == "g_bad_weather_factor" || varName == "g_rain_prob") {
            status.rain_prob_val = std::stof(varValue);
            status.rain_prob_ok = (status.rain_prob_val >= 0.10f);
        } else if (varName == "g_trailer_advanced_coupling") {
            status.advanced_coupling_val = std::stoi(varValue);
            status.advanced_coupling_ok = (status.advanced_coupling_val == 1);
        } else if (varName == "g_fuel_simulation") {
            status.fuel_simulation_val = std::stoi(varValue);
            status.fuel_simulation_ok = (status.fuel_simulation_val == 1);
        } else if (varName == "g_hardcore_simulation") {
            status.air_brake_val = std::stoi(varValue);
            status.air_brake_ok = (status.air_brake_val == 1);
        }
    } catch (...) {
        // Ignore parsing errors for non-numeric/custom cvars
    }
}

void ParseCvarLine(const std::string& line, HardcoreProfileStatus& status) {
    size_t usetPos = line.find("uset ");
    if (usetPos != std::string::npos) {
        size_t nameStart = usetPos + 5;
        size_t nameEnd = line.find(' ', nameStart);
        if (nameEnd == std::string::npos) return;

        std::string varName = line.substr(nameStart, nameEnd - nameStart);

        size_t quoteStart = line.find('"', nameEnd);
        if (quoteStart == std::string::npos) return;
        size_t quoteEnd = line.find('"', quoteStart + 1);
        if (quoteEnd == std::string::npos) return;

        std::string varValue = line.substr(quoteStart + 1, quoteEnd - quoteStart - 1);
        ApplyCvarValue(varName, varValue, status);
        return;
    }

    // Also capture developer console commands logged to game.log.txt (e.g. "00:05:12.345 : [console] g_traffic 0" or "g_police 0")
    static const char* kConsoleCvars[] = {
        "g_traffic",
        "g_fatigue",
        "g_police",
        "g_parking_difficulty",
        "g_road_events",
        "g_bad_weather_factor",
        "g_rain_prob",
        "g_trailer_advanced_coupling",
        "g_fuel_simulation",
        "g_hardcore_simulation",
    };

    for (const char* cvar : kConsoleCvars) {
        const size_t pos = line.find(cvar);
        if (pos == std::string::npos) continue;
        // Ensure token boundary before cvar name
        if (pos > 0) {
            const char prev = line[pos - 1];
            if (std::isalnum(static_cast<unsigned char>(prev)) || prev == '_') continue;
        }
        const size_t afterName = pos + std::strlen(cvar);
        if (afterName >= line.size() || (line[afterName] != ' ' && line[afterName] != '\t')) continue;

        size_t valStart = line.find_first_not_of(" \t\"'", afterName);
        if (valStart == std::string::npos) continue;
        size_t valEnd = line.find_first_of(" \t\r\n\"'", valStart);
        std::string varValue = (valEnd == std::string::npos)
                                   ? line.substr(valStart)
                                   : line.substr(valStart, valEnd - valStart);
        if (!varValue.empty() && (std::isdigit(static_cast<unsigned char>(varValue[0])) || varValue[0] == '-' || varValue[0] == '.')) {
            ApplyCvarValue(cvar, varValue, status);
        }
    }
}

std::string BytesToUpperHex(const std::string& input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 2);
    for (unsigned char c : input) {
        out.push_back(kHex[(c >> 4) & 0x0F]);
        out.push_back(kHex[c & 0x0F]);
    }
    return out;
}

std::string ToUpperAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return s;
}

std::string ExtractActiveProfileHexFromLog(const std::string& log_content) {
    if (log_content.empty()) return {};
    std::string active_hex;
    std::istringstream stream(log_content);
    std::string line;
    while (std::getline(stream, line)) {
        // 1. Direct profile selection lines:
        //    "New profile selected: 'Lemper'"
        //    "Set profile finished: 'Lemper'"
        const char* markers[] = {
            "New profile selected: '",
            "Set profile finished: '",
        };
        for (const char* marker : markers) {
            const size_t pos = line.find(marker);
            if (pos != std::string::npos) {
                const size_t start = pos + std::strlen(marker);
                const size_t end = line.find('\'', start);
                if (end != std::string::npos && end > start) {
                    active_hex = BytesToUpperHex(line.substr(start, end - start));
                }
            }
        }

        // 2. Fallback: UFS save path lines containing "/profiles/<HEX>/"
        //    e.g. "<MEMFILE><UFS>/steam/profiles/4C656D706572/save/autosave/game.sii"
        if (line.find("Loading save.") != std::string::npos) {
            const size_t ppos = line.find("/profiles/");
            if (ppos != std::string::npos) {
                const size_t hstart = ppos + 10;
                const size_t hend = line.find('/', hstart);
                if (hend != std::string::npos && hend > hstart) {
                    const std::string cand = line.substr(hstart, hend - hstart);
                    const bool all_hex = (cand.size() >= 2) && ((cand.size() % 2) == 0) &&
                                         std::all_of(cand.begin(), cand.end(), [](unsigned char ch) {
                                             return std::isxdigit(ch) != 0;
                                         });
                    if (all_hex) {
                        active_hex = ToUpperAscii(cand);
                    }
                }
            }
        }
    }
    return active_hex;
}

std::wstring ReadRegistryStringW(HKEY root, const wchar_t* subkey, const wchar_t* value_name) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buf[MAX_PATH * 2] = {0};
    DWORD buf_bytes = sizeof(buf);
    DWORD type = 0;
    const LONG res = RegQueryValueExW(
        hKey,
        value_name,
        nullptr,
        &type,
        reinterpret_cast<LPBYTE>(buf),
        &buf_bytes);
    RegCloseKey(hKey);
    if (res != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return {};
    }
    return std::wstring(buf);
}

std::filesystem::path GetSteamInstallPath() {
    static std::filesystem::path cached_path;
    static bool searched = false;
    if (searched) {
        return cached_path;
    }
    searched = true;

    std::error_code ec;
    const std::wstring candidates_w[] = {
        ReadRegistryStringW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"),
        ReadRegistryStringW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"),
        ReadRegistryStringW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath"),
    };

    for (const auto& w : candidates_w) {
        if (w.empty()) continue;
        std::filesystem::path p(w);
        if (std::filesystem::exists(p / "userdata", ec)) {
            cached_path = p;
            return cached_path;
        }
    }

    // Standard fallback via ProgramFiles(x86)
    wchar_t pf_buf[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"ProgramFiles(x86)", pf_buf, MAX_PATH) > 0) {
        std::filesystem::path p = std::filesystem::path(pf_buf) / L"Steam";
        if (std::filesystem::exists(p / "userdata", ec)) {
            cached_path = p;
            return cached_path;
        }
    }
    return cached_path;
}

std::vector<std::filesystem::path> CollectProfileRoots(const std::filesystem::path& game_dir) {
    std::vector<std::filesystem::path> roots;
    roots.push_back(game_dir / "profiles");
    roots.push_back(game_dir / "steam_profiles");

    // Steam Cloud profiles store their gameplay config.cfg under:
    // <SteamPath>/userdata/<steam_account_id>/<app_id>/remote/profiles/<profile_hex>/config.cfg
    // ETS2 AppID = 227300, ATS AppID = 270880
    const auto steam_path = GetSteamInstallPath();
    if (!steam_path.empty()) {
        std::error_code ec;
        const auto userdata_dir = steam_path / "userdata";
        if (std::filesystem::exists(userdata_dir, ec) && std::filesystem::is_directory(userdata_dir, ec)) {
            const std::string lower_dir = ToLowerAscii(game_dir.string());
            std::vector<const char*> app_ids;
            if (lower_dir.find("american truck simulator") != std::string::npos) {
                app_ids.push_back("270880");
            } else if (lower_dir.find("euro truck simulator 2") != std::string::npos) {
                app_ids.push_back("227300");
            } else {
                app_ids.push_back("227300");
                app_ids.push_back("270880");
            }

            for (const auto& account_entry : std::filesystem::directory_iterator(userdata_dir, ec)) {
                if (ec) break;
                if (!account_entry.is_directory(ec)) continue;
                for (const char* app_id : app_ids) {
                    const auto remote_profiles = account_entry.path() / app_id / "remote" / "profiles";
                    if (std::filesystem::exists(remote_profiles, ec) &&
                        std::filesystem::is_directory(remote_profiles, ec)) {
                        roots.push_back(remote_profiles);
                    }
                }
            }
        }
    }

    return roots;
}

std::filesystem::path FindActiveProfileConfig(
    const std::filesystem::path& game_dir,
    const std::string& preferred_profile_hex) {
    std::filesystem::path latestPath;
    std::filesystem::file_time_type latestTime{};
    bool foundAny = false;

    std::error_code ec;
    const auto roots = CollectProfileRoots(game_dir);

    auto consider_candidate = [&](const std::filesystem::path& candidate) {
        if (!std::filesystem::exists(candidate, ec)) return;
        const auto wt = std::filesystem::last_write_time(candidate, ec);
        if (ec) return;
        if (!foundAny || wt > latestTime) {
            latestTime = wt;
            latestPath = candidate;
            foundAny = true;
        }
    };

    // Pass 1: Prefer the active profile reported by game.log.txt (handles multiple profiles accurately)
    if (!preferred_profile_hex.empty()) {
        const std::string target_upper = ToUpperAscii(preferred_profile_hex);
        for (const auto& root : roots) {
            if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
                continue;
            }
            // Direct check first
            consider_candidate(root / target_upper / "config.cfg");
            // Case-insensitive directory fallback if hex folder case differs
            if (!foundAny) {
                for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
                    if (ec) break;
                    if (!entry.is_directory(ec)) continue;
                    if (ToUpperAscii(entry.path().filename().string()) == target_upper) {
                        consider_candidate(entry.path() / "config.cfg");
                    }
                }
            }
        }
        if (foundAny) {
            return latestPath;
        }
    }

    // Pass 2: Fallback to the most recently modified profile config.cfg across Local + Steam Cloud roots
    for (const auto& root : roots) {
        if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
            continue;
        }
        for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
            if (ec) break;
            if (!entry.is_directory(ec)) continue;
            consider_candidate(entry.path() / "config.cfg");
        }
    }

    return latestPath;
}

uint64_t MixFileSig(uint64_t seed, const std::filesystem::path& p) {
    std::error_code ec;
    if (p.empty() || !std::filesystem::exists(p, ec)) return seed;
    const auto wt = std::filesystem::last_write_time(p, ec);
    const auto sz = std::filesystem::file_size(p, ec);
    const uint64_t t = static_cast<uint64_t>(wt.time_since_epoch().count());
    const uint64_t s = static_cast<uint64_t>(sz);
    seed ^= t + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
    seed ^= s + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
    return seed;
}

} // namespace

uint64_t ProfileValidator::GetWatchedConfigSignature(const std::filesystem::path& game_dir) {
    if (game_dir.empty()) return 0;
    try {
        uint64_t sig = 0x517cc1b727220a95ULL;
        sig = MixFileSig(sig, game_dir / "config.cfg");
        sig = MixFileSig(sig, game_dir / "game.log.txt");
        const auto profileCfg = FindActiveProfileConfig(game_dir, {});
        sig = MixFileSig(sig, profileCfg);
        return sig;
    } catch (...) {
        return 0;
    }
}

HardcoreProfileStatus ProfileValidator::ScanProfileSettings(const std::filesystem::path& game_dir) {
    HardcoreProfileStatus status;
    if (game_dir.empty()) {
        return status;
    }

    try {
        // 1. Parse master config.cfg (global cvars such as g_traffic)
        std::filesystem::path configPath = game_dir / "config.cfg";
        std::string configContent = ReadFileShared(configPath, 131072);
        if (!configContent.empty()) {
            status.scanned = true;
            std::istringstream stream(configContent);
            std::string line;
            while (std::getline(stream, line)) {
                ParseCvarLine(line, status);
            }
        }

        // Read game.log.txt once so we can identify the exact active profile (Steam Cloud or Local)
        // AND scan for forbidden mods / live console overrides.
        std::filesystem::path logPath = game_dir / "game.log.txt";
        std::string logContent = ReadFileShared(logPath, 2097152); // scan last 2MB of log
        const std::string preferredProfileHex = ExtractActiveProfileHexFromLog(logContent);

        // 2. Parse active profile's config.cfg (holds all gameplay cvars: g_fatigue, g_police,
        //    g_parking_difficulty, g_road_events, g_bad_weather_factor, g_trailer_advanced_coupling,
        //    g_fuel_simulation, g_hardcore_simulation). Supports both Local profiles/ and Steam Cloud userdata/.
        const auto profileCfgPath = FindActiveProfileConfig(game_dir, preferredProfileHex);
        if (!profileCfgPath.empty()) {
            status.active_config_local_path = profileCfgPath.string();
            std::string profileContent = ReadFileShared(profileCfgPath, 131072);
            if (!profileContent.empty()) {
                status.scanned = true;
                std::istringstream stream(profileContent);
                std::string line;
                while (std::getline(stream, line)) {
                    ParseCvarLine(line, status);
                }
            }

            // Also parse sibling config_local.cfg if present (rare overrides)
            const auto siblingLocal = profileCfgPath.parent_path() / "config_local.cfg";
            std::error_code ec;
            if (std::filesystem::exists(siblingLocal, ec)) {
                std::string localContent = ReadFileShared(siblingLocal, 131072);
                if (!localContent.empty()) {
                    std::istringstream stream(localContent);
                    std::string line;
                    while (std::getline(stream, line)) {
                        ParseCvarLine(line, status);
                    }
                }
            }
        }

        // 3. Parse game.log.txt for loaded mods (reset on profile reload) and any live developer console overrides
        if (!logContent.empty()) {
            status.scanned = true;
            std::istringstream stream(logContent);
            std::string line;

            static const std::vector<std::string> forbiddenKeywords = {
                "no damage", "no_damage", "nodamage", "zero damage", "0% damage",
                "unlimited fuel", "infinite fuel", "infinit fuel", "free fuel",
                "no police", "no fines", "nofines",
                "disable fatigue", "no fatigue",
                "speed limit remover", "no speed limit",
                "unlimited money", "easy money", "economy mod"
            };

            // Conservative map-mod fingerprints. A false positive only hides a
            // driver from the canvas (they still appear as online presence), so
            // only well-known map package names are listed here.
            struct MapModKeyword {
                const char* keyword;
                const char* id;
                const char* name;
            };
            static const MapModKeyword mapModKeywords[] = {
                {"promods", "promods", "ProMods"},
                {"rusmap", "rusmap", "RusMap"},
                {"roextended", "roextended", "RoExtended"},
                {"southern region", "srm", "Southern Region"},
                {"great steppe", "great_steppe", "Great Steppe"},
                {"project balkans", "balkans", "Project Balkans"},
                {"poland rebuilding", "poland_rebuilding", "Poland Rebuilding"},
                {"red sea", "red_sea", "Red Sea"},
                {"sibirmap", "sibirmap", "SibirMap"},
                {"volga", "volga", "Volga Map"},
                {"grand utopia", "grand_utopia", "Grand Utopia"},
                {"eurafrica", "eurafrica", "Eurafrica"},
                {"maghreb", "maghreb", "Maghreb Map"},
                {"indonesia map", "indonesia", "Indonesia Map"},
                {"jrr map", "jrr", "JRR Map"},
            };

            // Determine whether game.log.txt was modified AFTER profile config.cfg (meaning console overrides may be newer)
            std::error_code ec;
            const auto logTime = std::filesystem::last_write_time(logPath, ec);
            const auto profileTime = !profileCfgPath.empty()
                                         ? std::filesystem::last_write_time(profileCfgPath, ec)
                                         : std::filesystem::file_time_type{};
            const bool logIsNewerThanProfile = profileCfgPath.empty() || (logTime > profileTime);

            while (std::getline(stream, line)) {
                // Reset mounted forbidden mods when user switches or reloads a profile in the same session
                if (line.find("Selected profile") != std::string::npos ||
                    line.find("Mounting profile") != std::string::npos ||
                    line.find("New profile selected") != std::string::npos) {
                    status.has_forbidden_mods = false;
                    status.forbidden_mods.clear();
                    status.detected_map_id.clear();
                    status.detected_map_name.clear();
                }

                // Apply cvar lines from game.log.txt only if profile config.cfg wasn't present, or for console commands / newer log overrides
                if (line.find("uset ") != std::string::npos) {
                    if (profileCfgPath.empty()) {
                        ParseCvarLine(line, status);
                    }
                } else if (logIsNewerThanProfile &&
                           (line.find("g_traffic") != std::string::npos ||
                            line.find("g_fatigue") != std::string::npos ||
                            line.find("g_police") != std::string::npos ||
                            line.find("g_parking_difficulty") != std::string::npos ||
                            line.find("g_road_events") != std::string::npos ||
                            line.find("g_bad_weather_factor") != std::string::npos ||
                            line.find("g_rain_prob") != std::string::npos ||
                            line.find("g_trailer_advanced_coupling") != std::string::npos ||
                            line.find("g_fuel_simulation") != std::string::npos ||
                            line.find("g_hardcore_simulation") != std::string::npos)) {
                    ParseCvarLine(line, status);
                }

                // Check for forbidden mods in mounting lines
                if (line.find("Mounting package") != std::string::npos ||
                    line.find("[zipfs]") != std::string::npos ||
                    line.find("[hashfs]") != std::string::npos) {
                    std::string lowerLine = ToLowerAscii(line);

                    for (const auto& mapKw : mapModKeywords) {
                        if (lowerLine.find(mapKw.keyword) == std::string::npos) continue;
                        if (status.detected_map_id.empty()) {
                            status.detected_map_id = mapKw.id;
                            status.detected_map_name = mapKw.name;
                        } else if (status.detected_map_name.find(mapKw.name) == std::string::npos) {
                            status.detected_map_name += " + ";
                            status.detected_map_name += mapKw.name;
                        }
                    }

                    for (const auto& kw : forbiddenKeywords) {
                        if (lowerLine.find(kw) != std::string::npos) {
                            status.has_forbidden_mods = true;
                            size_t colon = line.rfind(':');
                            std::string modName = (colon != std::string::npos) ? line.substr(0, colon) : line;
                            if (std::find(status.forbidden_mods.begin(), status.forbidden_mods.end(), modName) == status.forbidden_mods.end()) {
                                status.forbidden_mods.push_back(modName);
                            }
                            break;
                        }
                    }
                }
            }
        }
    } catch (...) {}

    return status;
}

} // namespace nismara::core

