#include "input/InputManager.h"
#include "core/GameAddresses.h"
#include "core/Log.h"

#include <imgui.h>

#include <utility>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace satf {

InputManager& InputManager::Get()
{
    static InputManager instance;
    return instance;
}

bool InputManager::Install(HWND hwnd, std::function<void()> onToggle, std::function<void()> onClose)
{
    if (installed_)
        return true;
    if (hwnd == nullptr || !IsWindow(hwnd))
    {
        SATF_LOG("InputManager: HWND tidak valid");
        return false;
    }

    onToggle_ = std::move(onToggle);
    onClose_  = std::move(onClose);
    hwnd_     = hwnd;

    patchGetMouseState_  = mem::Patch(game::kCPadGetMouseStateCall, {0x90, 0x90, 0x90, 0x90, 0x90}, {0xE8});
    patchMouseStateTest_ = mem::Patch(game::kCPadMouseStateTest, {0x33, 0xC0, 0x0F, 0x84}, {0x85, 0xC0, 0x0F, 0x8C});
    patchMouseSetPos_    = mem::Patch(game::kRsMouseSetPos, {0xC3});

    SetLastError(0);
    const LONG_PTR previous = SetWindowLongPtrA(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HookedWndProc));
    if (previous == 0 && GetLastError() != 0)
    {
        SATF_LOG("InputManager: SetWindowLongPtr gagal (%lu)", GetLastError());
        hwnd_ = nullptr;
        return false;
    }

    original_  = reinterpret_cast<WNDPROC>(previous);
    installed_ = true;
    SATF_LOG("InputManager: WndProc terpasang (HWND=%p)", static_cast<void*>(hwnd_));
    return true;
}

void InputManager::Uninstall()
{
    if (!installed_)
        return;

    SetCameraLocked(false);
    active_.store(false, std::memory_order_release);

    const LONG_PTR current = GetWindowLongPtrA(hwnd_, GWLP_WNDPROC);
    if (current == reinterpret_cast<LONG_PTR>(&HookedWndProc))
    {
        SetWindowLongPtrA(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_));
        SATF_LOG("InputManager: WndProc dikembalikan");
    }
    else
    {
        // Ada subclass lain di atas kita (mis. SA-MP). Kita tidak boleh memutus rantainya:
        // HookedWndProc tetap ada dan berjalan sebagai pass-through murni (installed_ = false).
        SATF_LOG("InputManager: WndProc lain berada di atas kita, mode pass-through");
    }

    installed_ = false;
}

void InputManager::SetUiActive(bool active)
{
    const bool wasActive = active_.exchange(active, std::memory_order_acq_rel);
    if (wasActive == active || !installed_)
        return;

    if (active)
    {
        ReleaseHeldGameKeys();
        SetCameraLocked(true);
    }
    else
    {
        SetCameraLocked(false);
    }
}

void InputManager::SetCameraLocked(bool locked)
{
    if (locked)
    {
        // Urutan penting: test/jump dipatch dulu, baru call-nya di-NOP.
        patchMouseStateTest_.Apply();
        patchGetMouseState_.Apply();
        patchMouseSetPos_.Apply();
    }
    else
    {
        patchMouseSetPos_.Restore();
        patchGetMouseState_.Restore();
        patchMouseStateTest_.Restore();
    }
}

void InputManager::ReleaseHeldGameKeys()
{
    if (original_ == nullptr)
        return;

    // Kirim WM_KEYUP langsung ke WndProc asli untuk setiap tombol yang sedang ditekan,
    // sehingga state keyboard GTA/SA-MP tidak "nyangkut" (karakter terus berjalan).
    for (int vk = 0x08; vk <= 0xFE; ++vk)
    {
        if (vk == VK_F5 || (vk >= VK_LSHIFT && vk <= VK_RMENU))
            continue;
        if ((GetAsyncKeyState(vk) & 0x8000) == 0)
            continue;

        const UINT scanCode = MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
        const LPARAM lParam = static_cast<LPARAM>(1u | (scanCode << 16) | (1u << 30) | (1u << 31));
        CallWindowProcA(original_, hwnd_, WM_KEYUP, static_cast<WPARAM>(vk), lParam);
    }
}

bool InputManager::IsBlockedInputMessage(UINT msg)
{
    switch (msg)
    {
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_CHAR:
    case WM_DEADCHAR:
    case WM_UNICHAR:
    case WM_INPUT:
        return true;
    default:
        break;
    }
    return msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST;
}

LRESULT CALLBACK InputManager::HookedWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    InputManager& self = Get();
    if (self.original_ == nullptr)
        return DefWindowProcA(hwnd, msg, wParam, lParam);
    if (!self.installed_)
        return CallWindowProcA(self.original_, hwnd, msg, wParam, lParam);
    return self.HandleMessage(hwnd, msg, wParam, lParam);
}

LRESULT InputManager::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    // F5: toggle UI. Bit 30 lParam = auto-repeat -> diabaikan.
    if (wParam == VK_F5 && (msg == WM_KEYDOWN || msg == WM_KEYUP))
    {
        if (msg == WM_KEYDOWN && (lParam & (1 << 30)) == 0 && onToggle_)
            onToggle_();
        return 0;
    }

    const bool active = active_.load(std::memory_order_acquire);
    const bool hasImGui = ImGui::GetCurrentContext() != nullptr;

    if (active && hasImGui)
    {
        if (msg == WM_KEYDOWN && wParam == VK_ESCAPE)
        {
            if (onClose_)
                onClose_();
            return 0;
        }

        const LRESULT handled = ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);

        if (IsBlockedInputMessage(msg))
            return 0;
        if (msg == WM_SETCURSOR && handled != 0)
            return handled;
    }
    else if (hasImGui)
    {
        // Tetap sinkronkan status fokus agar ImGui tidak menganggap tombol masih ditekan.
        switch (msg)
        {
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_ACTIVATEAPP:
            ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
            break;
        default:
            break;
        }
    }

    return CallWindowProcA(original_, hwnd, msg, wParam, lParam);
}

} // namespace satf
