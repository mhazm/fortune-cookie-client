#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace nismara::hooks {

/**
 * @brief Passive, read-only Gamepad & Steering Wheel hotkey listener.
 *        Uses XInput (dynamic LoadLibraryW) + Win32 winmm joyGetPosEx/joyGetDevCapsW.
 *        NEVER touches DirectInput8 or Force Feedback devices, ensuring zero conflicts
 *        or hotplug crashes with Logitech, Thrustmaster, Moza, Fanatec, or Xbox controllers.
 */
class ControllerHotkey {
public:
    static ControllerHotkey& Instance();

    ControllerHotkey(const ControllerHotkey&) = delete;
    ControllerHotkey& operator=(const ControllerHotkey&) = delete;

    void Start();
    void Shutdown();

    /**
     * @brief Enters capture mode for up to timeout_ms waiting for any newly pressed
     *        Gamepad or Steering Wheel button, then persists it to ConfigManager.
     */
    void StartCapture(int timeout_ms = 6000);
    void StartRadioCapture(int timeout_ms = 6000);
    void CancelCapture();
    bool IsCapturing() const noexcept { return capturing_.load(); }
    bool IsCapturingRadio() const noexcept { return capturing_.load() && radio_capturing_.load(); }

private:
    ControllerHotkey() = default;
    ~ControllerHotkey();

    void WorkerLoop();
    bool IsBindPressedNow(const std::string& bind) const;

    std::atomic<bool> running_{false};
    std::atomic<bool> capturing_{false};
    std::atomic<bool> radio_capturing_{false};
    std::atomic<int64_t> capture_deadline_ms_{0};
    std::thread worker_;
};

} // namespace nismara::hooks
