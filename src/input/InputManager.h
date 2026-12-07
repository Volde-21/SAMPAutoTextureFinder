#pragma once
#include "core/Memory.h"

#include <windows.h>
#include <atomic>
#include <functional>

namespace satf {

// Subclass WndProc game:
//  - F5 men-toggle UI (dari mana pun), ESC menutup UI.
//  - Saat UI aktif: semua input keyboard/mouse diteruskan ke ImGui dan TIDAK ke game/SA-MP,
//    kamera mouse dikunci (patch CPad/RsMouseSetPos), tombol yang sedang ditekan dilepas
//    agar karakter tidak terus berjalan.
class InputManager
{
public:
    static InputManager& Get();

    bool Install(HWND hwnd, std::function<void()> onToggle, std::function<void()> onClose);
    void Uninstall();

    // Harus dipanggil di thread game (WndProc / EndScene).
    void SetUiActive(bool active);
    bool IsUiActive() const { return active_.load(std::memory_order_acquire); }

    HWND Window() const { return hwnd_; }

private:
    InputManager() = default;
    InputManager(const InputManager&) = delete;
    InputManager& operator=(const InputManager&) = delete;

    static LRESULT CALLBACK HookedWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void ReleaseHeldGameKeys();
    void SetCameraLocked(bool locked);
    static bool IsBlockedInputMessage(UINT msg);

    HWND                  hwnd_      = nullptr;
    WNDPROC               original_  = nullptr;
    bool                  installed_ = false;
    std::atomic<bool>     active_{false};
    std::function<void()> onToggle_;
    std::function<void()> onClose_;

    mem::Patch patchGetMouseState_;
    mem::Patch patchMouseStateTest_;
    mem::Patch patchMouseSetPos_;
};

} // namespace satf
