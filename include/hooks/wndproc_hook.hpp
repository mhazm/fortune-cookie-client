#pragma once

#include <windows.h>
#include <atomic>

namespace nismara::hooks {

/**
 * @brief Intercepts the game's Win32 WndProc via SetWindowLongPtr to handle the
 *        F11 overlay toggle hotkey and route mouse/keyboard focus to Dear ImGui.
 */
class WndProcHook {
public:
    static WndProcHook& Instance();

    WndProcHook(const WndProcHook&) = delete;
    WndProcHook& operator=(const WndProcHook&) = delete;

    /**
     * @brief Attaches the WndProc hook to the target game window handle.
     */
    bool Install(HWND hwnd);

    /**
     * @brief Restores the original WndProc to the game window handle.
     */
    void Shutdown();

    /**
     * @brief Returns true if the WndProc hook is currently installed.
     */
    bool IsInstalled() const noexcept { return installed_.load(); }

    /**
     * @brief Safely toggles the Companion Phone overlay (respecting Gatekeeper & Cabin Driving checks).
     *        Can be invoked from WndProc (keyboard/mouse) or ControllerHotkey (gamepad/steering wheel).
     */
    void TriggerOverlayToggle();

    /**
     * @brief Enters capture mode so the next keyboard or mouse side button press becomes the new hotkey.
     */
    void StartKeyboardCapture();
    void CancelKeyboardCapture();
    bool IsCapturingKeyboard() const noexcept { return capturing_keyboard_.load(); }

    void StartRadioKeyboardCapture();
    void CancelRadioKeyboardCapture();
    bool IsCapturingRadioKeyboard() const noexcept { return radio_capturing_keyboard_.load(); }

private:
    WndProcHook() = default;
    ~WndProcHook() = default;

    static LRESULT CALLBACK HookedWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

    HWND hwnd_{nullptr};
    WNDPROC original_wndproc_{nullptr};
    bool is_unicode_{true};
    std::atomic<bool> installed_{false};
    std::atomic<bool> capturing_keyboard_{false};
    std::atomic<bool> radio_capturing_keyboard_{false};
    std::atomic<int64_t> radio_capture_deadline_ms_{0};
};

} // namespace nismara::hooks

