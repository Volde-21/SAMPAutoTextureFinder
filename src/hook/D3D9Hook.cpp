#include "hook/D3D9Hook.h"
#include "core/Log.h"

#include <kiero.h>

#include <atomic>
#include <cstdint>

#if !KIERO_INCLUDE_D3D9 || !KIERO_USE_MINHOOK
#error "Aktifkan KIERO_INCLUDE_D3D9 dan KIERO_USE_MINHOOK di third_party/kiero/kiero.h (jalankan setup_deps.ps1)"
#endif

namespace satf {

namespace {

using EndScene_t = HRESULT(__stdcall*)(IDirect3DDevice9*);
using Reset_t    = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

constexpr uint16_t kResetIndex    = 16;
constexpr uint16_t kEndSceneIndex = 42;

EndScene_t        g_originalEndScene = nullptr;
Reset_t           g_originalReset    = nullptr;
D3D9Callbacks     g_callbacks{};
std::atomic<bool> g_installed{false};
std::atomic<bool> g_enabled{false};
std::atomic<int>  g_inFlight{0};

struct InFlightGuard
{
    InFlightGuard() { g_inFlight.fetch_add(1, std::memory_order_acq_rel); }
    ~InFlightGuard() { g_inFlight.fetch_sub(1, std::memory_order_acq_rel); }
    InFlightGuard(const InFlightGuard&) = delete;
    InFlightGuard& operator=(const InFlightGuard&) = delete;
};

HRESULT __stdcall HookedEndScene(IDirect3DDevice9* device)
{
    {
        InFlightGuard guard;
        if (g_enabled.load(std::memory_order_acquire) && g_callbacks.onEndScene != nullptr)
            g_callbacks.onEndScene(device);
    }
    return g_originalEndScene(device);
}

HRESULT __stdcall HookedReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params)
{
    InFlightGuard guard;
    const bool enabled = g_enabled.load(std::memory_order_acquire);

    if (enabled && g_callbacks.onPreReset != nullptr)
        g_callbacks.onPreReset(device, params);

    const HRESULT hr = g_originalReset(device, params);

    if (enabled && g_callbacks.onPostReset != nullptr)
        g_callbacks.onPostReset(device, params, hr);

    return hr;
}

const char* StatusName(kiero::Status::Enum status)
{
    switch (status)
    {
    case kiero::Status::UnknownError:            return "UnknownError";
    case kiero::Status::NotSupportedError:       return "NotSupportedError";
    case kiero::Status::ModuleNotFoundError:     return "ModuleNotFoundError";
    case kiero::Status::AlreadyInitializedError: return "AlreadyInitializedError";
    case kiero::Status::NotInitializedError:     return "NotInitializedError";
    case kiero::Status::Success:                 return "Success";
    default:                                     return "?";
    }
}

} // namespace

bool D3D9Hook::Install(const D3D9Callbacks& callbacks)
{
    if (g_installed.load())
        return true;

    g_callbacks = callbacks;

    const kiero::Status::Enum initStatus = kiero::init(kiero::RenderType::D3D9);
    if (initStatus != kiero::Status::Success)
    {
        SATF_LOG("kiero::init(D3D9) gagal: %s", StatusName(initStatus));
        return false;
    }

    // Reset dipasang lebih dulu agar tidak ada jendela waktu EndScene aktif tanpa penanganan Reset.
    kiero::Status::Enum status = kiero::bind(kResetIndex, reinterpret_cast<void**>(&g_originalReset),
                                             reinterpret_cast<void*>(&HookedReset));
    if (status != kiero::Status::Success)
    {
        SATF_LOG("Hook Reset gagal: %s", StatusName(status));
        kiero::shutdown();
        return false;
    }

    status = kiero::bind(kEndSceneIndex, reinterpret_cast<void**>(&g_originalEndScene),
                         reinterpret_cast<void*>(&HookedEndScene));
    if (status != kiero::Status::Success)
    {
        SATF_LOG("Hook EndScene gagal: %s", StatusName(status));
        kiero::shutdown();
        return false;
    }

    g_enabled.store(true, std::memory_order_release);
    g_installed.store(true);
    SATF_LOG("Hook D3D9 terpasang (Reset #%u, EndScene #%u)", kResetIndex, kEndSceneIndex);
    return true;
}

void D3D9Hook::Uninstall()
{
    if (!g_installed.exchange(false))
        return;

    g_enabled.store(false, std::memory_order_release);
    kiero::shutdown(); // MH_DisableHook(MH_ALL_HOOKS); trampolin tetap valid untuk call yang sedang berjalan

    // Tunggu callback yang sedang berjalan selesai (maks ~500 ms).
    for (int i = 0; i < 50 && g_inFlight.load(std::memory_order_acquire) > 0; ++i)
        Sleep(10);

    SATF_LOG("Hook D3D9 dilepas");
}

bool D3D9Hook::IsInstalled()
{
    return g_installed.load();
}

} // namespace satf
