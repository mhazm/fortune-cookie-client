#include "hooks/dx11_hook.hpp"
#include "hooks/wndproc_hook.hpp"
#include "core/companion_gate.hpp"
#include "core/logger.hpp"
#include "ui/cabin_hud.hpp"
#include "ui/tablet_gui.hpp"
#include "ui/texture_manager.hpp"
#include "ui/web_surface_bridge.hpp"

#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

namespace nismara::hooks {

Dx11Hook& Dx11Hook::Instance() {
    static Dx11Hook instance;
    return instance;
}

void Dx11Hook::StartAsync() {
    if (started_.exchange(true)) {
        return;
    }
    stop_requested_.store(false);
    shutting_down_.store(false);
    worker_thread_ = std::thread(&Dx11Hook::WorkerThreadProc, this);
}

void Dx11Hook::Shutdown() {
    if (!started_.exchange(false)) {
        return;
    }
    shutting_down_.store(true);
    stop_requested_.store(true);

    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }

    // 1. Restore WndProc first so window messages bypass ImGui
    WndProcHook::Instance().Shutdown();

    // 2. Disable and remove MinHook detours
    if (hook_installed_.exchange(false)) {
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
    }

    // 3. Tear down Dear ImGui context, WebSurfaceBridge, and DX11 render target resources
    nismara::ui::WebSurfaceBridge::Instance().Shutdown();
    nismara::ui::TextureManager::Instance().ReleaseAll();
    if (imgui_initialized_.exchange(false)) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }

    CleanupRenderTarget();

    if (context_ != nullptr) {
        context_->Release();
        context_ = nullptr;
    }
    if (device_ != nullptr) {
        device_->Release();
        device_ = nullptr;
    }
}

namespace {

inline HRESULT SafeCallPresent(
    Dx11Hook::PresentFn fn,
    IDXGISwapChain* swap_chain,
    UINT sync_interval,
    UINT flags) {
    __try {
        return fn(swap_chain, sync_interval, flags);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return S_OK;
    }
}

inline HRESULT SafeCallPresent1(
    Dx11Hook::Present1Fn fn,
    IDXGISwapChain1* swap_chain,
    UINT sync_interval,
    UINT present_flags,
    const DXGI_PRESENT_PARAMETERS* present_params) {
    __try {
        return fn(swap_chain, sync_interval, present_flags, present_params);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return S_OK;
    }
}

inline HRESULT SafeCallResizeBuffers(
    Dx11Hook::ResizeBuffersFn fn,
    IDXGISwapChain* swap_chain,
    UINT buffer_count,
    UINT width,
    UINT height,
    DXGI_FORMAT new_format,
    UINT swap_chain_flags) {
    __try {
        return fn(swap_chain, buffer_count, width, height, new_format, swap_chain_flags);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return S_OK;
    }
}

inline void AddUniqueTarget(void* (&arr)[2], size_t& count, void* addr) {
    if (addr == nullptr || count >= 2) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        if (arr[i] == addr) {
            return;
        }
    }
    arr[count++] = addr;
}

std::string WideToUtf8(const wchar_t* wstr) {
    if (!wstr || !*wstr) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), len, nullptr, nullptr);
    return out;
}

std::string GetLoadedModulePathUtf8(const wchar_t* module_name) {
    HMODULE mod = GetModuleHandleW(module_name);
    if (!mod) {
        return "not_loaded";
    }
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(mod, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return "loaded";
    }
    return WideToUtf8(buf);
}

std::string FormatHrHex(HRESULT hr) {
    char buf[24] = {};
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned int>(hr));
    return std::string(buf);
}

DXGI_FORMAT ResolveTypelessRtvFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
            return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default:
            return fmt;
    }
}

thread_local bool g_in_present_hook = false;

inline BOOL SafeCallSetCursorPos(Dx11Hook::SetCursorPosFn fn, int x, int y) {
    __try {
        return fn(x, y);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return TRUE;
    }
}

inline BOOL SafeCallClipCursor(Dx11Hook::ClipCursorFn fn, const RECT* rect) {
    __try {
        return fn(rect);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return TRUE;
    }
}

inline HRESULT SafeCallDIAcquire(Dx11Hook::DIAcquireFn fn, IDirectInputDevice8W* device) {
    __try {
        return fn(device);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return DI_OK;
    }
}

inline HRESULT SafeCallDIUnacquire(Dx11Hook::DIUnacquireFn fn, IDirectInputDevice8W* device) {
    __try {
        return fn(device);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return DI_OK;
    }
}

inline HRESULT SafeCallDIGetDeviceState(
    Dx11Hook::DIGetDeviceStateFn fn,
    IDirectInputDevice8W* device,
    DWORD cb_data,
    LPVOID lpv_data) {
    __try {
        return fn(device, cb_data, lpv_data);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return DI_OK;
    }
}

inline HRESULT SafeCallDIGetDeviceData(
    Dx11Hook::DIGetDeviceDataFn fn,
    IDirectInputDevice8W* device,
    DWORD cb_object_data,
    LPDIDEVICEOBJECTDATA rgdod,
    LPDWORD pdw_in_out,
    DWORD dw_flags) {
    __try {
        return fn(device, cb_object_data, rgdod, pdw_in_out, dw_flags);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return DI_OK;
    }
}

inline bool SafeCheckMouseCaps(IDirectInputDevice8W* device, DIDEVCAPS* caps) {
    __try {
        return SUCCEEDED(device->GetCapabilities(caps));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool IsAnyInteractiveOverlayOpen() {
    return nismara::ui::TabletGui::Instance().IsVisible() ||
           nismara::ui::CabinHud::Instance().IsEditMode();
}

} // namespace

void Dx11Hook::OnDeviceChange() {
    last_device_change_tick_.store(GetTickCount64());
    active_mouse_device_.store(nullptr);
    mouse_unacquired_for_overlay_.store(false);
    for (size_t i = 0; i < kMaxCachedNonMouseDevices; ++i) {
        non_mouse_devices_[i].store(nullptr);
    }

    if (nismara::ui::TabletGui::Instance().IsVisible() || nismara::ui::CabinHud::Instance().IsEditMode()) {
        nismara::ui::TabletGui::Instance().SetVisible(false);
        nismara::ui::CabinHud::Instance().SetEditMode(false);
        last_frame_visible_ = false;
        if (original_clip_cursor_ != nullptr) {
            SafeCallClipCursor(original_clip_cursor_, nullptr);
        }
        CleanupRenderTarget();
    }
}

void Dx11Hook::OnOverlayVisibilityChanged(bool visible) {
    if (visible) {
        // Release any Win32 cursor clipping and mouse capture held by the game
        if (original_clip_cursor_ != nullptr) {
            SafeCallClipCursor(original_clip_cursor_, nullptr);
        } else {
            ClipCursor(nullptr);
        }
        ReleaseCapture();

        // Unacquire DirectInput8 mouse device so Windows unlocks OS cursor movement
        IDirectInputDevice8W* mouse_dev = active_mouse_device_.load();
        if (mouse_dev != nullptr && original_di_unacquire_ != nullptr) {
            SafeCallDIUnacquire(original_di_unacquire_, mouse_dev);
            mouse_unacquired_for_overlay_.store(true);
        }

        // Restore or center cursor inside the game window
        if (game_hwnd_ != nullptr && IsWindow(game_hwnd_)) {
            POINT target_pt = saved_overlay_cursor_pos_;
            if (target_pt.x < 0 || target_pt.y < 0) {
                RECT rc = {};
                if (GetClientRect(game_hwnd_, &rc)) {
                    target_pt.x = (rc.right - rc.left) / 2;
                    target_pt.y = (rc.bottom - rc.top) / 2;
                    ClientToScreen(game_hwnd_, &target_pt);
                }
            }
            if (target_pt.x >= 0 && target_pt.y >= 0) {
                if (original_set_cursor_pos_ != nullptr) {
                    SafeCallSetCursorPos(original_set_cursor_pos_, target_pt.x, target_pt.y);
                } else {
                    SetCursorPos(target_pt.x, target_pt.y);
                }
            }
        }
    } else {
        // Save current cursor position for the next time the tablet is opened
        GetCursorPos(&saved_overlay_cursor_pos_);

        // Re-acquire DirectInput8 mouse device so the game immediately regains mouse look/steering
        IDirectInputDevice8W* mouse_dev = active_mouse_device_.load();
        if (mouse_dev != nullptr && original_di_acquire_ != nullptr &&
            mouse_unacquired_for_overlay_.exchange(false)) {
            SafeCallDIAcquire(original_di_acquire_, mouse_dev);
        }
    }
}

void Dx11Hook::WorkerThreadProc() {
    try {
        // Enforce initial delay of 4 seconds (40 x 100ms) to avoid race conditions
        // with TruckersMP, DihaulMP, and Steam overlays during startup.
        for (int i = 0; i < 40; ++i) {
            if (stop_requested_.load()) {
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        ExtractedSwapChainTargets targets{};

        // Retry extracting dummy swapchains up to 10 times if the game window/DX11 is still initializing
        for (int attempt = 0; attempt < 10 && !stop_requested_.load(); ++attempt) {
            if (ExtractSwapChainVTables(targets) && (targets.present_count > 0 || targets.present1_count > 0)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }

        if (stop_requested_.load()) {
            return;
        }
        if (targets.present_count == 0 && targets.present1_count == 0) {
            core::Logger::Instance().Error("DX11", "Failed to extract IDXGISwapChain VTable after 10 attempts (overlay disabled)");
            return;
        }

        const MH_STATUS init_st = MH_Initialize();
        if (init_st != MH_OK) {
            core::Logger::Instance().Error("DX11", "MH_Initialize failed (status=" + std::to_string(static_cast<int>(init_st)) + ")");
            return;
        }

        // 1. Hook IDXGISwapChain::Present (#8), IDXGISwapChain1::Present1 (#22), and ResizeBuffers (#13)
        //    across both Flip-Model (loaded dxgi.dll / SnowyMoon / ReShade / DXVK) and legacy DISCARD swapchains.
        size_t hooked_present = 0;
        if (targets.present_count >= 1 && targets.present[0] != nullptr) {
            if (MH_CreateHook(
                    targets.present[0],
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedPresent),
                    reinterpret_cast<LPVOID*>(&original_present_)) == MH_OK) {
                ++hooked_present;
            }
        }
        if (targets.present_count >= 2 && targets.present[1] != nullptr) {
            if (MH_CreateHook(
                    targets.present[1],
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedPresentAlt),
                    reinterpret_cast<LPVOID*>(&original_present_alt_)) == MH_OK) {
                ++hooked_present;
            }
        }

        size_t hooked_present1 = 0;
        if (targets.present1_count >= 1 && targets.present1[0] != nullptr) {
            if (MH_CreateHook(
                    targets.present1[0],
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedPresent1),
                    reinterpret_cast<LPVOID*>(&original_present1_)) == MH_OK) {
                ++hooked_present1;
            }
        }
        if (targets.present1_count >= 2 && targets.present1[1] != nullptr) {
            if (MH_CreateHook(
                    targets.present1[1],
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedPresent1Alt),
                    reinterpret_cast<LPVOID*>(&original_present1_alt_)) == MH_OK) {
                ++hooked_present1;
            }
        }

        if (hooked_present == 0 && hooked_present1 == 0) {
            core::Logger::Instance().Error("DX11", "MH_CreateHook failed for all Present/Present1 targets");
            MH_Uninitialize();
            return;
        }

        size_t hooked_resize = 0;
        if (targets.resize_count >= 1 && targets.resize_buffers[0] != nullptr) {
            if (MH_CreateHook(
                    targets.resize_buffers[0],
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedResizeBuffers),
                    reinterpret_cast<LPVOID*>(&original_resize_buffers_)) == MH_OK) {
                ++hooked_resize;
            }
        }
        if (targets.resize_count >= 2 && targets.resize_buffers[1] != nullptr) {
            if (MH_CreateHook(
                    targets.resize_buffers[1],
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedResizeBuffersAlt),
                    reinterpret_cast<LPVOID*>(&original_resize_buffers_alt_)) == MH_OK) {
                ++hooked_resize;
            }
        }

        // 2. Hook user32.dll!SetCursorPos and user32.dll!ClipCursor so ETS2/ATS cannot
        //    force the OS cursor back to the center of the window while the tablet is open.
        HMODULE user32_mod = GetModuleHandleW(L"user32.dll");
        if (user32_mod != nullptr) {
            void* set_cursor_pos_addr = reinterpret_cast<void*>(GetProcAddress(user32_mod, "SetCursorPos"));
            if (set_cursor_pos_addr != nullptr) {
                MH_CreateHook(
                    set_cursor_pos_addr,
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedSetCursorPos),
                    reinterpret_cast<LPVOID*>(&original_set_cursor_pos_));
            }

            void* clip_cursor_addr = reinterpret_cast<void*>(GetProcAddress(user32_mod, "ClipCursor"));
            if (clip_cursor_addr != nullptr) {
                MH_CreateHook(
                    clip_cursor_addr,
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedClipCursor),
                    reinterpret_cast<LPVOID*>(&original_clip_cursor_));
            }
        }

        // 3. Hook DirectInput8 (IDirectInputDevice8W) so exclusive mouse lock is released
        //    and cabin camera rotation is suppressed while interacting with the tablet.
        void* di_acquire_addr = nullptr;
        void* di_unacquire_addr = nullptr;
        void* di_get_state_addr = nullptr;
        void* di_get_data_addr = nullptr;
        bool dinput_hooked = false;
        if (ExtractDirectInputVTable(&di_acquire_addr, &di_unacquire_addr, &di_get_state_addr, &di_get_data_addr)) {
            dinput_hooked = true;
            original_di_unacquire_ = reinterpret_cast<DIUnacquireFn>(di_unacquire_addr);

            if (di_acquire_addr != nullptr) {
                MH_CreateHook(
                    di_acquire_addr,
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedDIAcquire),
                    reinterpret_cast<LPVOID*>(&original_di_acquire_));
            }
            if (di_get_state_addr != nullptr) {
                MH_CreateHook(
                    di_get_state_addr,
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedDIGetDeviceState),
                    reinterpret_cast<LPVOID*>(&original_di_get_device_state_));
            }
            if (di_get_data_addr != nullptr) {
                MH_CreateHook(
                    di_get_data_addr,
                    reinterpret_cast<LPVOID>(&Dx11Hook::HookedDIGetDeviceData),
                    reinterpret_cast<LPVOID*>(&original_di_get_device_data_));
            }
        }

        const MH_STATUS enable_st = MH_EnableHook(MH_ALL_HOOKS);
        if (enable_st == MH_OK) {
            hook_installed_.store(true);
            core::Logger::Instance().Info(
                "DX11",
                "Overlay hooks installed (Present=" + std::to_string(hooked_present) +
                    ", Present1=" + std::to_string(hooked_present1) +
                    ", ResizeBuffers=" + std::to_string(hooked_resize) +
                    ", DirectInput8=" + (dinput_hooked ? "ok" : "skipped") +
                    ", dxgi=" + GetLoadedModulePathUtf8(L"dxgi.dll") +
                    ", d3d11=" + GetLoadedModulePathUtf8(L"d3d11.dll") + ")");

            // Diagnostic watchdog: wait 15s and warn once if zero Present/Present1 frames arrive
            // (immediately reveals OpenGL/Vulkan/DX12 or proxy wrapper conflicts in user logs).
            for (int i = 0; i < 75 && !stop_requested_.load(); ++i) {
                if (present_calls_.load() > 0) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            if (!stop_requested_.load() && present_calls_.load() == 0) {
                core::Logger::Instance().Warn(
                    "DX11",
                    "No DX11 Present/Present1 frames received after 15s (dxgi=" +
                        GetLoadedModulePathUtf8(L"dxgi.dll") +
                        ", d3d11=" + GetLoadedModulePathUtf8(L"d3d11.dll") +
                        ", d3d12=" + GetLoadedModulePathUtf8(L"d3d12.dll") +
                        ", opengl32=" + GetLoadedModulePathUtf8(L"opengl32.dll") +
                        ", vulkan=" + GetLoadedModulePathUtf8(L"vulkan-1.dll") + ")");
            }
        } else {
            core::Logger::Instance().Error("DX11", "MH_EnableHook failed (status=" + std::to_string(static_cast<int>(enable_st)) + ")");
            MH_Uninitialize();
        }
    } catch (...) {
        // Must never allow background thread exception to terminate host game
        try {
            core::Logger::Instance().Error("DX11", "Unexpected exception inside DX11 hook worker thread");
        } catch (...) {}
    }
}

bool Dx11Hook::ExtractSwapChainVTables(ExtractedSwapChainTargets& out_targets) {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"NismaraDummyDX11WndClass";

    RegisterClassExW(&wc);

    HWND dummy_hwnd = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"NismaraDummyDX11Wnd",
        WS_OVERLAPPEDWINDOW,
        0, 0, 100, 100,
        nullptr,
        nullptr,
        wc.hInstance,
        nullptr);

    if (dummy_hwnd == nullptr) {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }

    const D3D_FEATURE_LEVEL feature_levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};

    // Pass A: Modern Flip-Model swapchain via the currently loaded dxgi.dll (CreateDXGIFactory1 ->
    // IDXGIFactory2::CreateSwapChainForHwnd). This captures proxy dxgi.dll VTables (SnowyMoon,
    // ReShade, DXVK) as well as Windows 11 Flip-Model Present (#8) and Present1 (#22).
    {
        ID3D11Device* flip_device = nullptr;
        ID3D11DeviceContext* flip_context = nullptr;
        D3D_FEATURE_LEVEL flip_fl = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr_dev = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            0,
            feature_levels,
            2,
            D3D11_SDK_VERSION,
            &flip_device,
            &flip_fl,
            &flip_context);
        if (FAILED(hr_dev)) {
            hr_dev = D3D11CreateDevice(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                0,
                feature_levels,
                2,
                D3D11_SDK_VERSION,
                &flip_device,
                &flip_fl,
                &flip_context);
        }

        if (SUCCEEDED(hr_dev) && flip_device != nullptr) {
            using CreateDXGIFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);
            HMODULE dxgi_mod = GetModuleHandleW(L"dxgi.dll");
            if (!dxgi_mod) {
                dxgi_mod = LoadLibraryW(L"dxgi.dll");
            }
            auto create_factory1 = dxgi_mod
                ? reinterpret_cast<CreateDXGIFactory1Fn>(GetProcAddress(dxgi_mod, "CreateDXGIFactory1"))
                : nullptr;

            IDXGIFactory2* factory2 = nullptr;
            if (create_factory1 &&
                SUCCEEDED(create_factory1(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory2))) &&
                factory2 != nullptr) {
                DXGI_SWAP_CHAIN_DESC1 scd1 = {};
                scd1.Width = 2;
                scd1.Height = 2;
                scd1.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                scd1.SampleDesc.Count = 1;
                scd1.SampleDesc.Quality = 0;
                scd1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                scd1.BufferCount = 2;
                scd1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                scd1.Scaling = DXGI_SCALING_STRETCH;
                scd1.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;

                IDXGISwapChain1* flip_sc = nullptr;
                HRESULT hr_sc = factory2->CreateSwapChainForHwnd(
                    flip_device,
                    dummy_hwnd,
                    &scd1,
                    nullptr,
                    nullptr,
                    &flip_sc);
                if (FAILED(hr_sc)) {
                    scd1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
                    hr_sc = factory2->CreateSwapChainForHwnd(
                        flip_device,
                        dummy_hwnd,
                        &scd1,
                        nullptr,
                        nullptr,
                        &flip_sc);
                }
                if (SUCCEEDED(hr_sc) && flip_sc != nullptr) {
                    void** vtable = *reinterpret_cast<void***>(flip_sc);
                    AddUniqueTarget(out_targets.present, out_targets.present_count, vtable[8]);
                    AddUniqueTarget(out_targets.resize_buffers, out_targets.resize_count, vtable[13]);
                    AddUniqueTarget(out_targets.present1, out_targets.present1_count, vtable[22]);
                    flip_sc->Release();
                }
                factory2->Release();
            }
            if (flip_context) flip_context->Release();
            flip_device->Release();
        }
    }

    // Pass B: Classic D3D11CreateDeviceAndSwapChain (DXGI_SWAP_EFFECT_DISCARD) for legacy BitBlt
    // swapchains and fallback when CreateSwapChainForHwnd uses a different VTable than DISCARD.
    {
        DXGI_SWAP_CHAIN_DESC sd = {};
        sd.BufferCount = 1;
        sd.BufferDesc.Width = 2;
        sd.BufferDesc.Height = 2;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = dummy_hwnd;
        sd.SampleDesc.Count = 1;
        sd.SampleDesc.Quality = 0;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        IDXGISwapChain* dummy_swap_chain = nullptr;
        ID3D11Device* dummy_device = nullptr;
        ID3D11DeviceContext* dummy_context = nullptr;
        D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0;

        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            0,
            feature_levels,
            2,
            D3D11_SDK_VERSION,
            &sd,
            &dummy_swap_chain,
            &dummy_device,
            &feature_level,
            &dummy_context);

        if (FAILED(hr)) {
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr,
                D3D_DRIVER_TYPE_WARP,
                nullptr,
                0,
                feature_levels,
                2,
                D3D11_SDK_VERSION,
                &sd,
                &dummy_swap_chain,
                &dummy_device,
                &feature_level,
                &dummy_context);
        }

        if (SUCCEEDED(hr) && dummy_swap_chain != nullptr) {
            void** vtable = *reinterpret_cast<void***>(dummy_swap_chain);
            AddUniqueTarget(out_targets.present, out_targets.present_count, vtable[8]);
            AddUniqueTarget(out_targets.resize_buffers, out_targets.resize_count, vtable[13]);

            IDXGISwapChain1* sc1 = nullptr;
            if (SUCCEEDED(dummy_swap_chain->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&sc1))) &&
                sc1 != nullptr) {
                void** vtable1 = *reinterpret_cast<void***>(sc1);
                AddUniqueTarget(out_targets.present1, out_targets.present1_count, vtable1[22]);
                sc1->Release();
            }
        }

        if (dummy_swap_chain != nullptr) dummy_swap_chain->Release();
        if (dummy_context != nullptr) dummy_context->Release();
        if (dummy_device != nullptr) dummy_device->Release();
    }

    DestroyWindow(dummy_hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    return (out_targets.present_count > 0 || out_targets.present1_count > 0);
}

bool Dx11Hook::ExtractDirectInputVTable(
    void** out_acquire,
    void** out_unacquire,
    void** out_get_device_state,
    void** out_get_device_data) {
    HMODULE dinput8_mod = GetModuleHandleW(L"dinput8.dll");
    if (dinput8_mod == nullptr) {
        dinput8_mod = LoadLibraryW(L"dinput8.dll");
    }
    if (dinput8_mod == nullptr) {
        return false;
    }

    using DirectInput8CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    auto di8_create = reinterpret_cast<DirectInput8CreateFn>(GetProcAddress(dinput8_mod, "DirectInput8Create"));
    if (di8_create == nullptr) {
        return false;
    }

    IDirectInput8W* dinput = nullptr;
    if (FAILED(di8_create(
            GetModuleHandleW(nullptr),
            DIRECTINPUT_VERSION,
            IID_IDirectInput8W,
            reinterpret_cast<LPVOID*>(&dinput),
            nullptr)) ||
        dinput == nullptr) {
        return false;
    }

    IDirectInputDevice8W* dummy_mouse = nullptr;
    bool success = false;
    if (SUCCEEDED(dinput->CreateDevice(GUID_SysMouse, &dummy_mouse, nullptr)) && dummy_mouse != nullptr) {
        void** vtable = *reinterpret_cast<void***>(dummy_mouse);
        *out_acquire = vtable[7];           // IDirectInputDevice8W::Acquire
        *out_unacquire = vtable[8];         // IDirectInputDevice8W::Unacquire
        *out_get_device_state = vtable[9];  // IDirectInputDevice8W::GetDeviceState
        *out_get_device_data = vtable[10];  // IDirectInputDevice8W::GetDeviceData
        dummy_mouse->Release();
        success = true;
    }

    dinput->Release();
    return success;
}

void Dx11Hook::MarkNonMouseDevice(IDirectInputDevice8W* device) {
    if (device == nullptr) {
        return;
    }
    auto& self = Instance();
    for (size_t i = 0; i < kMaxCachedNonMouseDevices; ++i) {
        IDirectInputDevice8W* cur = self.non_mouse_devices_[i].load();
        if (cur == device) {
            return;
        }
        if (cur == nullptr) {
            IDirectInputDevice8W* expected = nullptr;
            if (self.non_mouse_devices_[i].compare_exchange_strong(expected, device)) {
                return;
            }
        }
    }
}

bool Dx11Hook::IsKnownNonMouseDevice(IDirectInputDevice8W* device) {
    if (device == nullptr) {
        return true;
    }
    auto& self = Instance();
    for (size_t i = 0; i < kMaxCachedNonMouseDevices; ++i) {
        if (self.non_mouse_devices_[i].load() == device) {
            return true;
        }
    }
    return false;
}

bool Dx11Hook::IsMouseDevice(IDirectInputDevice8W* device) {
    if (device == nullptr) {
        return false;
    }
    auto& self = Instance();
    if (device == self.active_mouse_device_.load()) {
        return true;
    }
    if (IsKnownNonMouseDevice(device)) {
        return false;
    }
    // Never call GetCapabilities while ETS2's [di8] subsystem is handling WM_DEVICECHANGE
    if (GetTickCount64() - self.last_device_change_tick_.load() < 2000ULL) {
        return false;
    }

    DIDEVCAPS caps = {};
    caps.dwSize = sizeof(DIDEVCAPS);
    if (SafeCheckMouseCaps(device, &caps)) {
        const BYTE dev_type = LOBYTE(caps.dwDevType);
        // DI8DEVTYPE_MOUSE (0x12) or legacy DIDEVTYPE_MOUSE (2)
        if (dev_type == DI8DEVTYPE_MOUSE || dev_type == 2) {
            self.active_mouse_device_.store(device);
            return true;
        }
        // Cache keyboard/joystick/wheel/gamepad so we never call GetCapabilities on it again
        MarkNonMouseDevice(device);
    }
    return false;
}

bool Dx11Hook::IsRealGameSwapChain(IDXGISwapChain* swap_chain, DXGI_SWAP_CHAIN_DESC* out_desc) {
    if (swap_chain == nullptr) {
        return false;
    }
    DXGI_SWAP_CHAIN_DESC sd = {};
    if (FAILED(swap_chain->GetDesc(&sd)) || sd.OutputWindow == nullptr) {
        return false;
    }
    if (!IsWindow(sd.OutputWindow) || !IsWindowVisible(sd.OutputWindow)) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(sd.OutputWindow, &pid);
    if (pid != GetCurrentProcessId()) {
        return false;
    }
    RECT rc = {};
    if (!GetClientRect(sd.OutputWindow, &rc)) {
        return false;
    }
    const LONG w = rc.right - rc.left;
    const LONG h = rc.bottom - rc.top;
    if (w < 320 || h < 240) {
        // Ignore tiny helper/dummy swapchains created by mods/wrappers (e.g. SnowyMoon/ReShade/Steam)
        return false;
    }
    if (out_desc != nullptr) {
        *out_desc = sd;
    }
    return true;
}

void Dx11Hook::CreateRenderTarget(IDXGISwapChain* swap_chain) {
    if (swap_chain == nullptr || device_ == nullptr || main_rtv_ != nullptr) {
        return;
    }

    ID3D11Texture2D* back_buffer = nullptr;
    const HRESULT hr_buf =
        swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back_buffer));
    if (FAILED(hr_buf) || back_buffer == nullptr) {
        if (!logged_rtv_error_) {
            logged_rtv_error_ = true;
            core::Logger::Instance().Warn("DX11", "SwapChain::GetBuffer(0) failed: " + FormatHrHex(hr_buf));
        }
        return;
    }

    D3D11_TEXTURE2D_DESC bb_desc = {};
    back_buffer->GetDesc(&bb_desc);
    bb_width_ = bb_desc.Width;
    bb_height_ = bb_desc.Height;

    HRESULT hr_rtv = device_->CreateRenderTargetView(back_buffer, nullptr, &main_rtv_);
    if (FAILED(hr_rtv) || main_rtv_ == nullptr) {
        // Fallback for TYPELESS backbuffers commonly used by SnowyMoon TAA / ReShade / HDR swapchains
        D3D11_RENDER_TARGET_VIEW_DESC rtv_desc = {};
        rtv_desc.Format = ResolveTypelessRtvFormat(bb_desc.Format);
        rtv_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        rtv_desc.Texture2D.MipSlice = 0;
        hr_rtv = device_->CreateRenderTargetView(back_buffer, &rtv_desc, &main_rtv_);
    }

    if (FAILED(hr_rtv) || main_rtv_ == nullptr) {
        if (!logged_rtv_error_) {
            logged_rtv_error_ = true;
            core::Logger::Instance().Warn(
                "DX11",
                "CreateRenderTargetView failed: " + FormatHrHex(hr_rtv) +
                    " (format=" + std::to_string(static_cast<int>(bb_desc.Format)) +
                    ", size=" + std::to_string(bb_desc.Width) + "x" + std::to_string(bb_desc.Height) + ")");
        }
    }
    back_buffer->Release();
}

void Dx11Hook::CleanupRenderTarget() {
    if (main_rtv_ != nullptr) {
        if (context_ != nullptr) {
            ID3D11RenderTargetView* bound_rtv = nullptr;
            ID3D11DepthStencilView* bound_dsv = nullptr;
            context_->OMGetRenderTargets(1, &bound_rtv, &bound_dsv);
            if (bound_rtv == main_rtv_) {
                ID3D11RenderTargetView* null_views[1] = {nullptr};
                context_->OMSetRenderTargets(1, null_views, bound_dsv);
            }
            if (bound_rtv != nullptr) bound_rtv->Release();
            if (bound_dsv != nullptr) bound_dsv->Release();
        }
        main_rtv_->Release();
        main_rtv_ = nullptr;
    }
    bb_width_ = 0;
    bb_height_ = 0;
}

void Dx11Hook::ResetImGuiForNewDevice() {
    WndProcHook::Instance().Shutdown();
    nismara::ui::WebSurfaceBridge::Instance().ReleaseD3DResources();
    nismara::ui::TextureManager::Instance().ReleaseAll();
    if (imgui_initialized_.exchange(false)) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    CleanupRenderTarget();
    if (context_ != nullptr) {
        context_->Release();
        context_ = nullptr;
    }
    if (device_ != nullptr) {
        device_->Release();
        device_ = nullptr;
    }
    active_swap_chain_ = nullptr;
    game_hwnd_ = nullptr;
    logged_rtv_error_ = false;
}

void Dx11Hook::InitializeImGui(IDXGISwapChain* swap_chain) {
    if (imgui_initialized_.load() || swap_chain == nullptr) {
        return;
    }

    DXGI_SWAP_CHAIN_DESC sd = {};
    if (!IsRealGameSwapChain(swap_chain, &sd)) {
        return;
    }

    const HRESULT hr_dev =
        swap_chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device_));
    if (FAILED(hr_dev) || device_ == nullptr) {
        if (!logged_get_device_error_) {
            logged_get_device_error_ = true;
            core::Logger::Instance().Warn(
                "DX11",
                "SwapChain::GetDevice(ID3D11Device) failed: " + FormatHrHex(hr_dev) +
                    " (game may be using DX12/Vulkan swapchain)");
        }
        return;
    }

    device_->GetImmediateContext(&context_);
    active_swap_chain_ = swap_chain;
    game_hwnd_ = sd.OutputWindow;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.IniFilename = nullptr;

    nismara::ui::TabletGui::Instance().InitializeStyle();
    nismara::ui::TextureManager::Instance().SetDevice(device_);

    ImGui_ImplWin32_Init(game_hwnd_);
    ImGui_ImplDX11_Init(device_, context_);

    WndProcHook::Instance().Install(game_hwnd_);

    imgui_initialized_.store(true);
    core::Logger::Instance().Info(
        "DX11",
        "ImGui & WndProc initialized (" + std::to_string(sd.BufferDesc.Width) + "x" +
            std::to_string(sd.BufferDesc.Height) +
            ", fmt=" + std::to_string(static_cast<int>(sd.BufferDesc.Format)) +
            ", swapEffect=" + std::to_string(static_cast<int>(sd.SwapEffect)) + ")");
}

BOOL WINAPI Dx11Hook::HookedSetCursorPos(int x, int y) {
    auto& self = Dx11Hook::Instance();
    if (!self.shutting_down_.load() && IsAnyInteractiveOverlayOpen()) {
        // Prevent the game from resetting the OS cursor back to the center of the window
        return TRUE;
    }
    if (self.original_set_cursor_pos_ != nullptr) {
        return SafeCallSetCursorPos(self.original_set_cursor_pos_, x, y);
    }
    return SetCursorPos(x, y);
}

BOOL WINAPI Dx11Hook::HookedClipCursor(const RECT* rect) {
    auto& self = Dx11Hook::Instance();
    if (!self.shutting_down_.load() && IsAnyInteractiveOverlayOpen()) {
        // Keep cursor unclipped while tablet overlay or HUD edit mode is open
        if (self.original_clip_cursor_ != nullptr) {
            SafeCallClipCursor(self.original_clip_cursor_, nullptr);
        }
        return ClipCursor(nullptr);
    }
    if (self.original_clip_cursor_ != nullptr) {
        return SafeCallClipCursor(self.original_clip_cursor_, rect);
    }
    return ClipCursor(rect);
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedDIAcquire(IDirectInputDevice8W* device) {
    auto& self = Dx11Hook::Instance();
    if (!self.shutting_down_.load() &&
        (GetTickCount64() - self.last_device_change_tick_.load() >= 2000ULL) &&
        IsAnyInteractiveOverlayOpen() &&
        IsMouseDevice(device)) {
        return DI_OK;
    }
    if (self.original_di_acquire_ != nullptr) {
        return SafeCallDIAcquire(self.original_di_acquire_, device);
    }
    return DI_OK;
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedDIGetDeviceState(
    IDirectInputDevice8W* device,
    DWORD cb_data,
    LPVOID lpv_data) {
    auto& self = Dx11Hook::Instance();
    if (!self.shutting_down_.load() &&
        (GetTickCount64() - self.last_device_change_tick_.load() >= 2000ULL)) {
        const bool is_mouse_format = (cb_data == sizeof(DIMOUSESTATE) || cb_data == sizeof(DIMOUSESTATE2));
        if (is_mouse_format) {
            self.active_mouse_device_.store(device);
        } else {
            // Keyboard (256) or Joystick/Wheel/Gamepad (80 / 272): cache as non-mouse without calling GetCapabilities
            MarkNonMouseDevice(device);
        }

        if (is_mouse_format) {
            if (IsAnyInteractiveOverlayOpen()) {
                if (!self.mouse_unacquired_for_overlay_.exchange(true) && self.original_di_unacquire_ != nullptr) {
                    SafeCallDIUnacquire(self.original_di_unacquire_, device);
                }
                if (lpv_data != nullptr && cb_data > 0) {
                    std::memset(lpv_data, 0, cb_data);
                }
                return DI_OK;
            } else if (self.mouse_unacquired_for_overlay_.exchange(false)) {
                if (self.original_di_acquire_ != nullptr) {
                    SafeCallDIAcquire(self.original_di_acquire_, device);
                }
            }
        }
    }

    if (self.original_di_get_device_state_ != nullptr) {
        return SafeCallDIGetDeviceState(self.original_di_get_device_state_, device, cb_data, lpv_data);
    }
    return DI_OK;
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedDIGetDeviceData(
    IDirectInputDevice8W* device,
    DWORD cb_object_data,
    LPDIDEVICEOBJECTDATA rgdod,
    LPDWORD pdw_in_out,
    DWORD dw_flags) {
    auto& self = Dx11Hook::Instance();
    const bool overlay_visible = IsAnyInteractiveOverlayOpen();
    const bool needs_reacquire = self.mouse_unacquired_for_overlay_.load();

    // Fast path: when phone is closed and mouse doesn't need re-acquire, pass straight through
    // without touching any COM methods on joysticks/wheels/gamepads!
    if (!self.shutting_down_.load() &&
        (overlay_visible || needs_reacquire) &&
        (GetTickCount64() - self.last_device_change_tick_.load() >= 2000ULL)) {
        const bool is_mouse = IsMouseDevice(device);

        if (overlay_visible) {
            if (is_mouse) {
                if (!self.mouse_unacquired_for_overlay_.exchange(true) && self.original_di_unacquire_ != nullptr) {
                    SafeCallDIUnacquire(self.original_di_unacquire_, device);
                }
                if (pdw_in_out != nullptr) {
                    *pdw_in_out = 0;
                }
                return DI_OK;
            }
        } else if (is_mouse && self.mouse_unacquired_for_overlay_.exchange(false)) {
            if (self.original_di_acquire_ != nullptr) {
                SafeCallDIAcquire(self.original_di_acquire_, device);
            }
        }
    }

    if (self.original_di_get_device_data_ != nullptr) {
        return SafeCallDIGetDeviceData(self.original_di_get_device_data_, device, cb_object_data, rgdod, pdw_in_out, dw_flags);
    }
    return DI_OK;
}

void Dx11Hook::RenderOverlayForSwapChain(IDXGISwapChain* swap_chain, const char* source_name) {
    if (swap_chain == nullptr) {
        return;
    }

    present_calls_.fetch_add(1, std::memory_order_relaxed);

    try {
        DXGI_SWAP_CHAIN_DESC sd = {};
        if (!IsRealGameSwapChain(swap_chain, &sd)) {
            return;
        }
        if (IsIconic(sd.OutputWindow)) {
            return;
        }

        if (!logged_first_present_) {
            logged_first_present_ = true;
            core::Logger::Instance().Info(
                "DX11",
                std::string("First frame received via ") + (source_name ? source_name : "Present") +
                    " (" + std::to_string(sd.BufferDesc.Width) + "x" + std::to_string(sd.BufferDesc.Height) +
                    ", fmt=" + std::to_string(static_cast<int>(sd.BufferDesc.Format)) +
                    ", swapEffect=" + std::to_string(static_cast<int>(sd.SwapEffect)) + ")");
        }

        if (!imgui_initialized_.load()) {
            // Stay completely inert while Nismara Companion is not running
            if (!nismara::core::IsCompanionAppRunning()) {
                return;
            }
            InitializeImGui(swap_chain);
        } else if (swap_chain != active_swap_chain_ || game_hwnd_ != sd.OutputWindow || !IsWindow(game_hwnd_)) {
            // SwapChain or output window changed (e.g. SnowyMoon/ReShade swapchain recreate or display mode switch)
            ID3D11Device* incoming_dev = nullptr;
            if (SUCCEEDED(swap_chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&incoming_dev))) &&
                incoming_dev != nullptr) {
                const bool same_device = (incoming_dev == device_);
                incoming_dev->Release();
                if (same_device) {
                    CleanupRenderTarget();
                    active_swap_chain_ = swap_chain;
                    if (game_hwnd_ != sd.OutputWindow) {
                        WndProcHook::Instance().Shutdown();
                        game_hwnd_ = sd.OutputWindow;
                        ImGui_ImplWin32_Shutdown();
                        ImGui_ImplWin32_Init(game_hwnd_);
                        WndProcHook::Instance().Install(game_hwnd_);
                    }
                } else {
                    core::Logger::Instance().Info("DX11", "Detected new ID3D11Device on swapchain; re-initializing overlay");
                    ResetImGuiForNewDevice();
                    if (nismara::core::IsCompanionAppRunning()) {
                        InitializeImGui(swap_chain);
                    }
                }
            }
        }

        if (imgui_initialized_.load() && context_ != nullptr) {
            // Safety Guard: Strictly restrict phone overlay to active truck cabin driving sessions
            // AND require Nismara Companion to remain running.
            const bool was_visible = nismara::ui::TabletGui::Instance().IsVisible();
            const bool was_hud_edit = nismara::ui::CabinHud::Instance().IsEditMode();
            const bool companion_running = nismara::core::IsCompanionAppRunning();
            const bool can_render =
                nismara::core::TelemetryState::Instance().IsInCabinDrivingSession() &&
                companion_running;
            if (!can_render) {
                if (was_visible) {
                    nismara::ui::TabletGui::Instance().SetVisible(false);
                }
                if (was_hud_edit) {
                    nismara::ui::CabinHud::Instance().SetEditMode(false);
                }
            }

            const bool tablet_visible = nismara::ui::TabletGui::Instance().IsVisible() && can_render;
            const bool hud_edit_mode = nismara::ui::CabinHud::Instance().IsEditMode() && can_render;
            const bool hud_visible = can_render && nismara::ui::CabinHud::Instance().ShouldRender();
            const bool radio_notification =
                can_render && nismara::ui::TabletGui::Instance().HasRadioNotification();
            const bool interactive_visible = tablet_visible || hud_edit_mode;

            if (interactive_visible != last_frame_visible_) {
                last_frame_visible_ = interactive_visible;
                OnOverlayVisibilityChanged(interactive_visible);
            }
            if (!tablet_visible && !radio_notification && !hud_visible && main_rtv_ != nullptr) {
                // Immediately release swapchain backbuffer reference when all overlays are hidden
                CleanupRenderTarget();
            }

            if (tablet_visible || radio_notification || hud_visible) {
                if (main_rtv_ == nullptr) {
                    CreateRenderTarget(swap_chain);
                }

                if (main_rtv_ != nullptr) {
                    if (tablet_visible) {
                        // Initialize and update Ultralight web surface bridge on-demand (NEVER for Cabin HUD!)
                        auto& web_bridge = nismara::ui::WebSurfaceBridge::Instance();
                        if (!web_bridge.IsInitialized() && !web_bridge_init_attempted_) {
                            web_bridge_init_attempted_ = true;
                            web_bridge.Initialize();
                        }
                        if (web_bridge.IsInitialized()) {
                            web_bridge.DispatchTelemetry();
                            web_bridge.UpdateTexture(device_, context_);
                        }
                    }

                    ImGui_ImplDX11_NewFrame();
                    ImGui_ImplWin32_NewFrame();
                    {
                        ImGuiIO& frame_io = ImGui::GetIO();
                        if (bb_width_ > 0 && bb_height_ > 0 &&
                            frame_io.DisplaySize.x > 1.0f && frame_io.DisplaySize.y > 1.0f) {
                            frame_io.DisplayFramebufferScale = ImVec2(
                                static_cast<float>(bb_width_) / frame_io.DisplaySize.x,
                                static_cast<float>(bb_height_) / frame_io.DisplaySize.y);
                        } else {
                            frame_io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
                        }
                    }
                    ImGui::NewFrame();

                    ImGui::GetIO().MouseDrawCursor = interactive_visible;
                    if (hud_visible) {
                        nismara::ui::CabinHud::Instance().Render();
                    }
                    if (tablet_visible) {
                        nismara::ui::TabletGui::Instance().Render();
                    }
                    if (radio_notification) {
                        nismara::ui::TabletGui::Instance().RenderRadioNotification();
                    }

                    ImGui::Render();

                    // Save & restore OM render targets so wrappers (SnowyMoon/ReShade/DXVK) keep intact pipeline state
                    ID3D11RenderTargetView* prev_rtv = nullptr;
                    ID3D11DepthStencilView* prev_dsv = nullptr;
                    context_->OMGetRenderTargets(1, &prev_rtv, &prev_dsv);
                    context_->OMSetRenderTargets(1, &main_rtv_, nullptr);
                    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                    context_->OMSetRenderTargets(1, &prev_rtv, prev_dsv);
                    if (prev_rtv != nullptr) prev_rtv->Release();
                    if (prev_dsv != nullptr) prev_dsv->Release();
                }
            }
        }
    } catch (...) {
        // Overlay rendering error must never take down the swap chain
    }
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedPresent(IDXGISwapChain* swap_chain, UINT sync_interval, UINT flags) {
    auto& self = Dx11Hook::Instance();
    if (self.shutting_down_.load() || self.original_present_ == nullptr) {
        return (self.original_present_ != nullptr)
            ? SafeCallPresent(self.original_present_, swap_chain, sync_interval, flags)
            : S_OK;
    }
    if ((flags & DXGI_PRESENT_TEST) == 0 && !g_in_present_hook) {
        g_in_present_hook = true;
        self.RenderOverlayForSwapChain(swap_chain, "Present");
        const HRESULT hr = SafeCallPresent(self.original_present_, swap_chain, sync_interval, flags);
        g_in_present_hook = false;
        return hr;
    }
    return SafeCallPresent(self.original_present_, swap_chain, sync_interval, flags);
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedPresentAlt(IDXGISwapChain* swap_chain, UINT sync_interval, UINT flags) {
    auto& self = Dx11Hook::Instance();
    if (self.shutting_down_.load() || self.original_present_alt_ == nullptr) {
        return (self.original_present_alt_ != nullptr)
            ? SafeCallPresent(self.original_present_alt_, swap_chain, sync_interval, flags)
            : S_OK;
    }
    if ((flags & DXGI_PRESENT_TEST) == 0 && !g_in_present_hook) {
        g_in_present_hook = true;
        self.RenderOverlayForSwapChain(swap_chain, "Present(alt)");
        const HRESULT hr = SafeCallPresent(self.original_present_alt_, swap_chain, sync_interval, flags);
        g_in_present_hook = false;
        return hr;
    }
    return SafeCallPresent(self.original_present_alt_, swap_chain, sync_interval, flags);
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedPresent1(
    IDXGISwapChain1* swap_chain,
    UINT sync_interval,
    UINT present_flags,
    const DXGI_PRESENT_PARAMETERS* present_params) {
    auto& self = Dx11Hook::Instance();
    if (self.shutting_down_.load() || self.original_present1_ == nullptr) {
        return (self.original_present1_ != nullptr)
            ? SafeCallPresent1(self.original_present1_, swap_chain, sync_interval, present_flags, present_params)
            : S_OK;
    }
    if ((present_flags & DXGI_PRESENT_TEST) == 0 && !g_in_present_hook) {
        g_in_present_hook = true;
        self.RenderOverlayForSwapChain(swap_chain, "Present1");
        const HRESULT hr =
            SafeCallPresent1(self.original_present1_, swap_chain, sync_interval, present_flags, present_params);
        g_in_present_hook = false;
        return hr;
    }
    return SafeCallPresent1(self.original_present1_, swap_chain, sync_interval, present_flags, present_params);
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedPresent1Alt(
    IDXGISwapChain1* swap_chain,
    UINT sync_interval,
    UINT present_flags,
    const DXGI_PRESENT_PARAMETERS* present_params) {
    auto& self = Dx11Hook::Instance();
    if (self.shutting_down_.load() || self.original_present1_alt_ == nullptr) {
        return (self.original_present1_alt_ != nullptr)
            ? SafeCallPresent1(self.original_present1_alt_, swap_chain, sync_interval, present_flags, present_params)
            : S_OK;
    }
    if ((present_flags & DXGI_PRESENT_TEST) == 0 && !g_in_present_hook) {
        g_in_present_hook = true;
        self.RenderOverlayForSwapChain(swap_chain, "Present1(alt)");
        const HRESULT hr =
            SafeCallPresent1(self.original_present1_alt_, swap_chain, sync_interval, present_flags, present_params);
        g_in_present_hook = false;
        return hr;
    }
    return SafeCallPresent1(self.original_present1_alt_, swap_chain, sync_interval, present_flags, present_params);
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedResizeBuffers(
    IDXGISwapChain* swap_chain,
    UINT buffer_count,
    UINT width,
    UINT height,
    DXGI_FORMAT new_format,
    UINT swap_chain_flags) {
    auto& self = Dx11Hook::Instance();
    if (self.active_swap_chain_ == nullptr || swap_chain == self.active_swap_chain_) {
        try {
            nismara::ui::WebSurfaceBridge::Instance().ReleaseD3DResources();
            self.CleanupRenderTarget();
        } catch (...) {}
    }

    if (self.original_resize_buffers_ != nullptr) {
        return SafeCallResizeBuffers(
            self.original_resize_buffers_,
            swap_chain,
            buffer_count,
            width,
            height,
            new_format,
            swap_chain_flags);
    }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE Dx11Hook::HookedResizeBuffersAlt(
    IDXGISwapChain* swap_chain,
    UINT buffer_count,
    UINT width,
    UINT height,
    DXGI_FORMAT new_format,
    UINT swap_chain_flags) {
    auto& self = Dx11Hook::Instance();
    if (self.active_swap_chain_ == nullptr || swap_chain == self.active_swap_chain_) {
        try {
            nismara::ui::WebSurfaceBridge::Instance().ReleaseD3DResources();
            self.CleanupRenderTarget();
        } catch (...) {}
    }

    if (self.original_resize_buffers_alt_ != nullptr) {
        return SafeCallResizeBuffers(
            self.original_resize_buffers_alt_,
            swap_chain,
            buffer_count,
            width,
            height,
            new_format,
            swap_chain_flags);
    }
    return S_OK;
}

} // namespace nismara::hooks
