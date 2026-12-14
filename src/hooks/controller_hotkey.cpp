#include "hooks/controller_hotkey.hpp"
#include "core/companion_gate.hpp"
#include "core/config_manager.hpp"
#include "core/logger.hpp"
#include "core/radio_link.hpp"
#include "hooks/wndproc_hook.hpp"

#include <windows.h>
#include <mmsystem.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <vector>

namespace nismara::hooks {

namespace {

// Minimal XInput structs & function pointer (loaded dynamically so zero DLL dependency)
#pragma pack(push, 1)
struct XInputGamepadRaw {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
};
struct XInputStateRaw {
    DWORD dwPacketNumber;
    XInputGamepadRaw Gamepad;
};
#pragma pack(pop)

using XInputGetStateFn = DWORD(WINAPI*)(DWORD dwUserIndex, XInputStateRaw* pState);

XInputGetStateFn ResolveXInputGetState() {
    static XInputGetStateFn fn = nullptr;
    static bool attempted = false;
    if (attempted) return fn;
    attempted = true;

    const wchar_t* dlls[] = {L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll"};
    for (const wchar_t* name : dlls) {
        HMODULE mod = LoadLibraryW(name);
        if (mod) {
            fn = reinterpret_cast<XInputGetStateFn>(GetProcAddress(mod, "XInputGetState"));
            if (fn) break;
        }
    }
    return fn;
}

std::string WideToUtf8(const wchar_t* wstr) {
    if (!wstr || wstr[0] == L'\0') return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::string FormatHex4(unsigned val) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04X", val & 0xFFFFu);
    return buf;
}

std::string XInputButtonLabel(WORD mask) {
    switch (mask) {
        case 0x0001: return "Gamepad • D-Pad Atas";
        case 0x0002: return "Gamepad • D-Pad Bawah";
        case 0x0004: return "Gamepad • D-Pad Kiri";
        case 0x0008: return "Gamepad • D-Pad Kanan";
        case 0x0010: return "Gamepad • Start / Menu";
        case 0x0020: return "Gamepad • Back / View";
        case 0x0040: return "Gamepad • L3";
        case 0x0080: return "Gamepad • R3";
        case 0x0100: return "Gamepad • LB";
        case 0x0200: return "Gamepad • RB";
        case 0x1000: return "Gamepad • A";
        case 0x2000: return "Gamepad • B";
        case 0x4000: return "Gamepad • X";
        case 0x8000: return "Gamepad • Y";
        default:     return "Gamepad • Tombol";
    }
}

std::string CleanDeviceLabel(WORD vid, WORD pid, const std::string& raw_name) {
    // Known popular steering wheel vendor/product names for friendly display
    if (vid == 0x046D) {
        if (pid == 0xC24F) return "Logitech G29";
        if (pid == 0xC262) return "Logitech G920";
        if (pid == 0xC266 || pid == 0xC267 || pid == 0xC26E) return "Logitech G923";
        if (pid == 0xC29B) return "Logitech G27";
        if (pid == 0xC299) return "Logitech G25";
        if (pid == 0xC29A) return "Logitech DFGT";
        return "Logitech Wheel";
    }
    if (vid == 0x044F) return "Thrustmaster";
    if (vid == 0x346E) return "MOZA Racing";
    if (vid == 0x0EB7) return "Fanatec";
    if (vid == 0x054C) return "PlayStation Controller";
    if (vid == 0x045E) return "Xbox Controller";

    if (!raw_name.empty() && raw_name != "Microsoft PC-joystick driver") {
        return raw_name;
    }
    return "Controller";
}

int64_t NowSteadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

struct JoySnapshot {
    bool connected{false};
    WORD vid{0};
    WORD pid{0};
    DWORD buttons{0};
    std::string name{};
};

void PollAllJoysticks(std::array<JoySnapshot, 16>& out) {
    const UINT max_devs = std::min<UINT>(joyGetNumDevs(), 16);
    for (UINT i = 0; i < max_devs; ++i) {
        out[i] = JoySnapshot{};
        JOYINFOEX ji{};
        ji.dwSize = sizeof(ji);
        ji.dwFlags = JOY_RETURNBUTTONS;
        if (joyGetPosEx(i, &ji) != JOYERR_NOERROR) {
            continue;
        }
        JOYCAPSW caps{};
        if (joyGetDevCapsW(i, &caps, sizeof(caps)) != JOYERR_NOERROR) {
            continue;
        }
        out[i].connected = true;
        out[i].vid = caps.wMid;
        out[i].pid = caps.wPid;
        out[i].buttons = ji.dwButtons;
        out[i].name = WideToUtf8(caps.szPname);
    }
}

void PollAllXInput(std::array<WORD, 4>& out) {
    out.fill(0);
    auto fn = ResolveXInputGetState();
    if (!fn) return;
    for (DWORD i = 0; i < 4; ++i) {
        XInputStateRaw st{};
        if (fn(i, &st) == ERROR_SUCCESS) {
            out[i] = st.Gamepad.wButtons;
        }
    }
}

bool IsCurrentProcessForeground() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

} // namespace

ControllerHotkey& ControllerHotkey::Instance() {
    static ControllerHotkey instance;
    return instance;
}

ControllerHotkey::~ControllerHotkey() {
    Shutdown();
}

void ControllerHotkey::Start() {
    if (running_.exchange(true)) {
        return;
    }
    worker_ = std::thread(&ControllerHotkey::WorkerLoop, this);
}

void ControllerHotkey::Shutdown() {
    capturing_.store(false);
    if (!running_.exchange(false)) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
}

void ControllerHotkey::StartCapture(int timeout_ms) {
    capture_deadline_ms_.store(NowSteadyMs() + std::max(1500, timeout_ms));
    radio_capturing_.store(false);
    capturing_.store(true);
}

void ControllerHotkey::StartRadioCapture(int timeout_ms) {
    capture_deadline_ms_.store(NowSteadyMs() + std::max(1500, timeout_ms));
    radio_capturing_.store(true);
    capturing_.store(true);
}

void ControllerHotkey::CancelCapture() {
    capturing_.store(false);
}

bool ControllerHotkey::IsBindPressedNow(const std::string& bind) const {
    if (bind.empty()) return false;

    // Format 1: xinput:<hex_mask> (e.g. "xinput:0020")
    if (bind.rfind("xinput:", 0) == 0) {
        try {
            const unsigned mask = static_cast<unsigned>(std::stoul(bind.substr(7), nullptr, 16));
            if (mask == 0) return false;
            std::array<WORD, 4> xst{};
            PollAllXInput(xst);
            for (WORD w : xst) {
                if ((w & mask) == mask) return true;
            }
        } catch (...) {}
        return false;
    }

    // Format 2: joy:<vid_hex>:<pid_hex>:btn:<1..32>
    if (bind.rfind("joy:", 0) == 0) {
        std::istringstream iss(bind);
        std::string p0, p_vid, p_pid, p_kind, p_btn;
        if (!std::getline(iss, p0, ':') ||
            !std::getline(iss, p_vid, ':') ||
            !std::getline(iss, p_pid, ':') ||
            !std::getline(iss, p_kind, ':') ||
            !std::getline(iss, p_btn, ':')) {
            return false;
        }
        if (p_kind != "btn") return false;
        try {
            const unsigned target_vid = static_cast<unsigned>(std::stoul(p_vid, nullptr, 16));
            const unsigned target_pid = static_cast<unsigned>(std::stoul(p_pid, nullptr, 16));
            const int btn_num = std::stoi(p_btn);
            if (btn_num < 1 || btn_num > 32) return false;
            const DWORD btn_mask = (1u << (btn_num - 1));

            std::array<JoySnapshot, 16> joys{};
            PollAllJoysticks(joys);
            for (const auto& j : joys) {
                if (j.connected && j.vid == target_vid && j.pid == target_pid) {
                    if ((j.buttons & btn_mask) != 0) return true;
                }
            }
        } catch (...) {}
    }
    return false;
}

void ControllerHotkey::WorkerLoop() {
    try {
        bool was_pressed = false;
        bool capture_initialized = false;
        std::array<WORD, 4> base_xinput{};
        std::array<JoySnapshot, 16> base_joys{};

        while (running_.load()) {
            const bool is_cap = capturing_.load();

            if (is_cap) {
                const bool capture_radio = radio_capturing_.load();
                if (NowSteadyMs() > capture_deadline_ms_.load()) {
                    capturing_.store(false);
                    radio_capturing_.store(false);
                    capture_initialized = false;
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    continue;
                }

                if (!capture_initialized) {
                    // Snapshot current resting state so held shifter gears / toggle switches are ignored!
                    PollAllXInput(base_xinput);
                    PollAllJoysticks(base_joys);
                    capture_initialized = true;
                    std::this_thread::sleep_for(std::chrono::milliseconds(40));
                    continue;
                }

                // 1. Check XInput rising edge first
                std::array<WORD, 4> cur_x{};
                PollAllXInput(cur_x);
                bool captured = false;
                for (size_t i = 0; i < 4 && !captured; ++i) {
                    const WORD newly = static_cast<WORD>(cur_x[i] & ~base_xinput[i]);
                    if (newly != 0) {
                        // Pick lowest set bit
                        const WORD single = static_cast<WORD>(newly & (~newly + 1));
                        const std::string bind = "xinput:" + FormatHex4(single);
                        const std::string label = XInputButtonLabel(single);
                        if (capture_radio) {
                            core::ConfigManager::Instance().SetRadioPttControllerBind(bind, label);
                        } else {
                            core::ConfigManager::Instance().SetToggleControllerBind(bind, label);
                        }
                        core::ConfigManager::Instance().Save();
                        core::Logger::Instance().Info("INPUT", "Captured controller bind: " + bind + " (" + label + ")");
                        capturing_.store(false);
                        radio_capturing_.store(false);
                        capture_initialized = false;
                        was_pressed = true; // prevent immediate toggle on same press
                        captured = true;
                    }
                }

                // 2. Check winmm Joysticks / Steering Wheels rising edge
                if (!captured) {
                    std::array<JoySnapshot, 16> cur_j{};
                    PollAllJoysticks(cur_j);
                    for (size_t i = 0; i < 16 && !captured; ++i) {
                        if (!cur_j[i].connected) continue;
                        const DWORD prev_btns = base_joys[i].connected ? base_joys[i].buttons : 0;
                        const DWORD newly = cur_j[i].buttons & ~prev_btns;
                        if (newly != 0) {
                            for (int b = 0; b < 32; ++b) {
                                if (newly & (1u << b)) {
                                    const int btn_num = b + 1;
                                    const std::string bind =
                                        "joy:" + FormatHex4(cur_j[i].vid) + ":" + FormatHex4(cur_j[i].pid) +
                                        ":btn:" + std::to_string(btn_num);
                                    const std::string dev_label =
                                        CleanDeviceLabel(cur_j[i].vid, cur_j[i].pid, cur_j[i].name);
                                    const std::string label = dev_label + " • Tombol " + std::to_string(btn_num);
                                    if (capture_radio) {
                                        core::ConfigManager::Instance().SetRadioPttControllerBind(bind, label);
                                    } else {
                                        core::ConfigManager::Instance().SetToggleControllerBind(bind, label);
                                    }
                                    core::ConfigManager::Instance().Save();
                                    core::Logger::Instance().Info("INPUT", "Captured steering/joy bind: " + bind + " (" + label + ")");
                                    capturing_.store(false);
                                    radio_capturing_.store(false);
                                    capture_initialized = false;
                                    was_pressed = true;
                                    captured = true;
                                    break;
                                }
                            }
                        }
                    }
                }

                std::this_thread::sleep_for(std::chrono::milliseconds(35));
                continue;
            }

            capture_initialized = false;
            if (!core::IsCompanionAppRunning()) {
                core::RadioLink::Instance().SetControllerPtt(false);
                was_pressed = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }

            // Radio PTT on gamepad / steering wheel (hold to talk).
            {
                const std::string ptt_bind =
                    core::ConfigManager::Instance().GetConfig().radio_ptt_controller_bind;
                const bool ptt_down =
                    !ptt_bind.empty() && IsCurrentProcessForeground() && IsBindPressedNow(ptt_bind);
                core::RadioLink::Instance().SetControllerPtt(ptt_down);
            }

            const std::string bind = core::ConfigManager::Instance().GetConfig().toggle_controller_bind;
            if (bind.empty()) {
                was_pressed = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }

            if (!IsCurrentProcessForeground()) {
                was_pressed = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
                continue;
            }

            const bool pressed = IsBindPressedNow(bind);
            if (pressed && !was_pressed) {
                WndProcHook::Instance().TriggerOverlayToggle();
            }
            was_pressed = pressed;

            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }
    } catch (...) {}
}

} // namespace nismara::hooks
