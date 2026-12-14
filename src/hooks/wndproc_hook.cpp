#include "hooks/wndproc_hook.hpp"
#include "core/api_client.hpp"
#include "core/companion_gate.hpp"
#include "core/config_manager.hpp"
#include "core/logger.hpp"
#include "core/radio_link.hpp"
#include "core/telemetry_state.hpp"
#include "hooks/dx11_hook.hpp"
#include "ui/cabin_hud.hpp"
#include "ui/tablet_gui.hpp"

#include "imgui.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {
LRESULT SafeCallWindowProc(WNDPROC proc, bool is_unicode, HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (proc == nullptr) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    __try {
        return is_unicode ? CallWindowProcW(proc, hWnd, uMsg, wParam, lParam)
                          : CallWindowProcA(proc, hWnd, uMsg, wParam, lParam);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
}
} // namespace

namespace nismara::hooks {

WndProcHook& WndProcHook::Instance() {
    static WndProcHook instance;
    return instance;
}

bool WndProcHook::Install(HWND hwnd) {
    if (installed_.load() || hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }

    hwnd_ = hwnd;
    is_unicode_ = (IsWindowUnicode(hwnd_) != FALSE);

    if (is_unicode_) {
        original_wndproc_ = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProcHook::HookedWndProc)));
    } else {
        original_wndproc_ = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrA(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProcHook::HookedWndProc)));
    }

    if (original_wndproc_ == nullptr) {
        hwnd_ = nullptr;
        return false;
    }

    installed_.store(true);
    return true;
}

void WndProcHook::Shutdown() {
    if (!installed_.exchange(false)) {
        return;
    }

    if (hwnd_ != nullptr && original_wndproc_ != nullptr && IsWindow(hwnd_)) {
        if (is_unicode_) {
            SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_wndproc_));
        } else {
            SetWindowLongPtrA(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_wndproc_));
        }
    }

    original_wndproc_ = nullptr;
    hwnd_ = nullptr;
    capturing_keyboard_.store(false);
}

void WndProcHook::StartKeyboardCapture() {
    capturing_keyboard_.store(true);
}

void WndProcHook::CancelKeyboardCapture() {
    capturing_keyboard_.store(false);
}

void WndProcHook::StartRadioKeyboardCapture() {
    capturing_keyboard_.store(false);
    radio_capture_deadline_ms_.store(static_cast<int64_t>(GetTickCount64()) + 8000);
    radio_capturing_keyboard_.store(true);
}

void WndProcHook::CancelRadioKeyboardCapture() {
    radio_capturing_keyboard_.store(false);
}

void WndProcHook::TriggerOverlayToggle() {
    // Gatekeeper 1: Only toggle phone if Nismara Companion App is running in the background!
    if (!nismara::core::IsCompanionAppRunning()) {
        if (nismara::ui::TabletGui::Instance().IsVisible()) {
            nismara::ui::TabletGui::Instance().SetVisible(false);
            Dx11Hook::Instance().OnOverlayVisibilityChanged(false);
        }
        return;
    }

    // Gatekeeper 2: Strictly restrict phone toggle to active truck cabin driving sessions!
    if (!nismara::core::TelemetryState::Instance().IsInCabinDrivingSession()) {
        if (nismara::ui::TabletGui::Instance().IsVisible()) {
            nismara::ui::TabletGui::Instance().SetVisible(false);
            Dx11Hook::Instance().OnOverlayVisibilityChanged(false);
        }
        return;
    }

    nismara::ui::TabletGui::Instance().ToggleVisible();
    const bool visible = nismara::ui::TabletGui::Instance().IsVisible();
    Dx11Hook::Instance().OnOverlayVisibilityChanged(visible);

    if (visible) {
        const auto acc = nismara::core::TelemetryState::Instance().GetDriverAccount();
        if (acc.status == nismara::core::AccountSyncStatus::Disconnected &&
            !nismara::core::ConfigManager::Instance().GetConfig().driver_token.empty()) {
            nismara::core::ApiClient::Instance().SyncAccountAsync();
        }
    }
}

namespace {
int CurrentModifierMask() {
    int mask = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mask |= 1;
    if (GetAsyncKeyState(VK_MENU) & 0x8000) mask |= 2;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mask |= 4;
    return mask;
}

bool IsPureModifierVk(int vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_LWIN || vk == VK_RWIN;
}
} // namespace

LRESULT CALLBACK WndProcHook::HookedWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    auto& self = WndProcHook::Instance();

    // On hardware device hotplug (joystick/gamepad/wheel connected or disconnected),
    // immediately clear cached DirectInput pointers and pass straight to the game
    // without letting ImGui poll XInput/DirectInput during ETS2's [di8] enumeration.
    if (uMsg == WM_DEVICECHANGE) {
        Dx11Hook::Instance().OnDeviceChange();
        return SafeCallWindowProc(self.original_wndproc_, self.is_unicode_, hWnd, uMsg, wParam, lParam);
    }

    // Handle keyboard/mouse side-button capture mode (Phone Settings or Radio PTT)
    if (self.radio_capturing_keyboard_.load() &&
        static_cast<int64_t>(GetTickCount64()) > self.radio_capture_deadline_ms_.load()) {
        self.radio_capturing_keyboard_.store(false);
    }
    if (self.capturing_keyboard_.load() || self.radio_capturing_keyboard_.load()) {
        const bool capture_radio = self.radio_capturing_keyboard_.load();
        if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) {
            const int vk = static_cast<int>(wParam);
            if (vk == VK_ESCAPE) {
                self.capturing_keyboard_.store(false);
                self.radio_capturing_keyboard_.store(false);
                return 0;
            }
            if (!IsPureModifierVk(vk)) {
                const int mod = CurrentModifierMask();
                if (capture_radio) {
                    nismara::core::ConfigManager::Instance().SetRadioPttHotkey(vk, mod);
                } else {
                    nismara::core::ConfigManager::Instance().SetToggleHotkey(vk, mod);
                }
                nismara::core::ConfigManager::Instance().Save();
                nismara::core::Logger::Instance().Info(
                    "INPUT",
                    std::string(capture_radio ? "Captured radio PTT hotkey: " : "Captured keyboard hotkey: ") +
                        nismara::core::ConfigManager::FormatHotkeyLabel(vk, mod));
                self.capturing_keyboard_.store(false);
                self.radio_capturing_keyboard_.store(false);
                return 0;
            }
            return 0;
        }
        if (uMsg == WM_XBUTTONDOWN) {
            const WORD xbtn = GET_XBUTTON_WPARAM(wParam);
            const int vk = (xbtn == XBUTTON2) ? VK_XBUTTON2 : VK_XBUTTON1;
            const int mod = CurrentModifierMask();
            if (capture_radio) {
                nismara::core::ConfigManager::Instance().SetRadioPttHotkey(vk, mod);
            } else {
                nismara::core::ConfigManager::Instance().SetToggleHotkey(vk, mod);
            }
            nismara::core::ConfigManager::Instance().Save();
            nismara::core::Logger::Instance().Info(
                "INPUT",
                std::string(capture_radio ? "Captured radio PTT mouse button: " : "Captured mouse hotkey: ") +
                    nismara::core::ConfigManager::FormatHotkeyLabel(vk, mod));
            self.capturing_keyboard_.store(false);
            self.radio_capturing_keyboard_.store(false);
            return 0;
        }
    }

    // Radio PTT (keyboard): track hold state without swallowing the key.
    if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYUP) {
        const auto cfg = nismara::core::ConfigManager::Instance().GetConfig();
        if (static_cast<int>(wParam) == cfg.radio_ptt_vk) {
            const bool is_down = (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN);
            const int cur_mod = CurrentModifierMask();
            const bool mod_ok =
                (cfg.radio_ptt_mod == 0 && cur_mod == 0) ||
                (cfg.radio_ptt_mod != 0 && cur_mod == cfg.radio_ptt_mod);
            if (is_down && mod_ok && nismara::core::IsCompanionAppRunning()) {
                nismara::core::RadioLink::Instance().SetKeyboardPtt(true);
            } else if (!is_down) {
                nismara::core::RadioLink::Instance().SetKeyboardPtt(false);
            }
        }
    }

    // Check toggle hotkey (Keyboard + optional Ctrl/Alt/Shift modifiers, Default: VK_F11)
    // and Cabin HUD hotkeys (Default: Alt+A toggle, Alt+Shift+A edit position, ESC exits edit mode)
    if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) {
        const auto cfg = nismara::core::ConfigManager::Instance().GetConfig();
        const bool is_repeat = (lParam & (1LL << 30)) != 0;
        const int vk = static_cast<int>(wParam);
        const int cur_mod = CurrentModifierMask();

        if (!is_repeat && vk == VK_ESCAPE && nismara::ui::CabinHud::Instance().IsEditMode()) {
            nismara::ui::CabinHud::Instance().SetEditMode(false);
            Dx11Hook::Instance().OnOverlayVisibilityChanged(nismara::ui::TabletGui::Instance().IsVisible());
            return 0;
        }

        if (!is_repeat && nismara::core::IsCompanionAppRunning() &&
            nismara::core::TelemetryState::Instance().IsInCabinDrivingSession()) {
            const auto hud_cfg = nismara::ui::CabinHud::Instance().GetSettings();
            const bool edit_match =
                hud_cfg.edit_hotkey_vk > 0 && vk == hud_cfg.edit_hotkey_vk &&
                ((hud_cfg.edit_hotkey_mod == 0 && cur_mod == 0) ||
                 (hud_cfg.edit_hotkey_mod != 0 && cur_mod == hud_cfg.edit_hotkey_mod));
            if (edit_match) {
                nismara::ui::CabinHud::Instance().ToggleEditMode();
                const bool interactive =
                    nismara::ui::TabletGui::Instance().IsVisible() ||
                    nismara::ui::CabinHud::Instance().IsEditMode();
                Dx11Hook::Instance().OnOverlayVisibilityChanged(interactive);
                return 0;
            }

            const bool toggle_match =
                hud_cfg.toggle_hotkey_vk > 0 && vk == hud_cfg.toggle_hotkey_vk &&
                ((hud_cfg.toggle_hotkey_mod == 0 && cur_mod == 0) ||
                 (hud_cfg.toggle_hotkey_mod != 0 && cur_mod == hud_cfg.toggle_hotkey_mod));
            if (toggle_match) {
                nismara::ui::CabinHud::Instance().ToggleEnabled();
                return 0;
            }
        }

        if (vk == cfg.toggle_hotkey_vk && !is_repeat) {
            if ((cfg.toggle_hotkey_mod == 0 && cur_mod == 0) ||
                (cfg.toggle_hotkey_mod != 0 && cur_mod == cfg.toggle_hotkey_mod)) {
                self.TriggerOverlayToggle();
                return 0;
            }
        }
    }

    // Also support Mouse Side Buttons (Mouse 4 / Mouse 5) if configured as toggle hotkey
    if (uMsg == WM_XBUTTONDOWN) {
        const auto cfg = nismara::core::ConfigManager::Instance().GetConfig();
        const WORD xbtn = GET_XBUTTON_WPARAM(wParam);
        const int vk = (xbtn == XBUTTON2) ? VK_XBUTTON2 : VK_XBUTTON1;
        if (vk == cfg.toggle_hotkey_vk) {
            const int cur_mod = CurrentModifierMask();
            if ((cfg.toggle_hotkey_mod == 0 && cur_mod == 0) ||
                (cfg.toggle_hotkey_mod != 0 && cur_mod == cfg.toggle_hotkey_mod)) {
                self.TriggerOverlayToggle();
                return 0;
            }
        }
    }

    // On focus loss (Alt+Tab, Windows key, task switch), automatically close overlay & HUD edit mode
    if ((uMsg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) || uMsg == WM_KILLFOCUS) {
        nismara::core::RadioLink::Instance().SetKeyboardPtt(false);
        const bool was_open =
            nismara::ui::TabletGui::Instance().IsVisible() ||
            nismara::ui::CabinHud::Instance().IsEditMode();
        if (was_open) {
            nismara::ui::TabletGui::Instance().SetVisible(false);
            nismara::ui::CabinHud::Instance().SetEditMode(false);
            Dx11Hook::Instance().OnOverlayVisibilityChanged(false);
        }
    }

    // When tablet overlay or Cabin HUD Edit Mode is active, route inputs to ImGui and block game camera/controls
    if ((nismara::ui::TabletGui::Instance().IsVisible() || nismara::ui::CabinHud::Instance().IsEditMode()) &&
        ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam);

        switch (uMsg) {
            // Suppress Raw Input (used by ETS2/ATS for cabin camera rotation)
            case WM_INPUT:
                return 0;

            // Suppress Win32 mouse messages from reaching the simulation
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
            case WM_MBUTTONDBLCLK:
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP:
            case WM_XBUTTONDBLCLK:
            case WM_SETCURSOR:
                return 1;

            // Suppress keyboard messages when typing in ImGui inputs
            case WM_KEYDOWN:
            case WM_KEYUP:
            case WM_SYSKEYDOWN:
            case WM_SYSKEYUP:
            case WM_CHAR:
                if (ImGui::GetIO().WantCaptureKeyboard || ImGui::GetIO().WantTextInput) {
                    return 0;
                }
                break;

            default:
                break;
        }
    }

    if (uMsg == WM_NCDESTROY) {
        WNDPROC orig = self.original_wndproc_;
        const bool is_unicode = self.is_unicode_;
        self.Shutdown();
        return SafeCallWindowProc(orig, is_unicode, hWnd, uMsg, wParam, lParam);
    }

    if (self.original_wndproc_ != nullptr) {
        return SafeCallWindowProc(self.original_wndproc_, self.is_unicode_, hWnd, uMsg, wParam, lParam);
    }

    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

} // namespace nismara::hooks

