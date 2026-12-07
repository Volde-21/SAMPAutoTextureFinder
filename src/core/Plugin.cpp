#include "core/Plugin.h"
#include "core/GameAddresses.h"
#include "core/GameVersion.h"
#include "core/Log.h"
#include "core/Memory.h"
#include "core/Paths.h"
#include "data/TextureDatabase.h"
#include "hook/D3D9Hook.h"
#include "hook/DeviceResources.h"
#include "input/InputManager.h"
#include "scanner/scanner.h"
#include "texture/texture_manager.h"
#include "ui/TextureBrowser.h"
#include "ui/Theme.h"
#include "ui/ThumbnailProvider.h"

#include <d3d9.h>
#include <imgui.h>
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>

#include <atomic>
#include <exception>
#include <memory>

namespace satf::Plugin {

namespace {

constexpr int kMaxImGuiInitAttempts = 120;

struct PluginState
{
    HMODULE           module          = nullptr;
    HANDLE            bootstrapThread = nullptr;
    std::atomic<bool> stopRequested{false};

    // Field di bawah hanya disentuh dari thread game (EndScene / Reset / WndProc).
    bool               imguiReady      = false;
    bool               imguiInitFailed = false;
    int                initAttempts    = 0;
    IDirect3DDevice9*  device          = nullptr;
    HWND               hwnd            = nullptr;

    IThumbnailProvider*                    thumbnails = nullptr; // TextureManager atau placeholder
    std::unique_ptr<NullThumbnailProvider> nullThumbnails;
    std::unique_ptr<TextureBrowser>        browser;
};

PluginState g;

bool IsBackBufferBound(IDirect3DDevice9* device)
{
    IDirect3DSurface9* renderTarget = nullptr;
    IDirect3DSurface9* backBuffer   = nullptr;
    bool bound = false;

    if (SUCCEEDED(device->GetRenderTarget(0, &renderTarget)) &&
        SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
    {
        bound = (renderTarget == backBuffer);
    }

    if (renderTarget != nullptr)
        renderTarget->Release();
    if (backBuffer != nullptr)
        backBuffer->Release();
    return bound;
}

void DestroyImGui()
{
    if (!g.imguiReady)
        return;
    ImGui_ImplDX9_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    g.imguiReady = false;
}

bool InitImGui(IDirect3DDevice9* device)
{
    D3DDEVICE_CREATION_PARAMETERS creation{};
    HWND hwnd = nullptr;
    if (SUCCEEDED(device->GetCreationParameters(&creation)))
        hwnd = creation.hFocusWindow;
    if (hwnd == nullptr || !IsWindow(hwnd))
        hwnd = game::ReadGameWindow();
    if (hwnd == nullptr)
        return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename  = nullptr; // tidak menulis imgui.ini ke folder GTA
    io.LogFilename  = nullptr;
    io.ConfigErrorRecovery              = true;
    io.ConfigErrorRecoveryEnableAssert  = false;
    io.ConfigErrorRecoveryEnableTooltip = false;

    theme::Apply();
    theme::LoadFonts();

    if (!ImGui_ImplWin32_Init(hwnd))
    {
        SATF_LOG("ImGui_ImplWin32_Init gagal");
        ImGui::DestroyContext();
        return false;
    }
    if (!ImGui_ImplDX9_Init(device))
    {
        SATF_LOG("ImGui_ImplDX9_Init gagal");
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }

    g.imguiReady = true;
    g.device     = device;
    g.hwnd       = hwnd;

    // Thumbnail: TextureManager (atlas + LRU + worker). Bila GPU/atlas gagal, pakai placeholder.
    // TextureManager mendaftar ke DeviceResources sehingga OnDeviceLost()/OnDeviceReset()
    // dipanggil dari hook IDirect3DDevice9::Reset (OnPreReset / OnPostReset di bawah).
    g.nullThumbnails = std::make_unique<NullThumbnailProvider>();
    if (TextureManager::Get().Initialize(device))
    {
        g.thumbnails = &TextureManager::Get();
    }
    else
    {
        SATF_LOG("TextureManager gagal diinisialisasi, preview memakai placeholder");
        g.thumbnails = g.nullThumbnails.get();
    }

    g.browser = std::make_unique<TextureBrowser>(TextureDatabase::Get(), *g.thumbnails);
    g.browser->SetRescanHandler([] { TextureScanner::Get().Rescan(); });

    const bool inputOk = InputManager::Get().Install(
        hwnd,
        [] { SetOverlayVisible(!IsOverlayVisible()); },
        [] { SetOverlayVisible(false); });

    if (!inputOk)
    {
        SATF_LOG("InputManager gagal dipasang, ImGui dibatalkan");
        g.browser.reset();
        g.thumbnails = nullptr;
        TextureManager::Get().Shutdown(false);
        g.nullThumbnails.reset();
        DestroyImGui();
        g.device = nullptr;
        g.hwnd   = nullptr;
        return false;
    }

    SATF_LOG("ImGui siap (device=%p, hwnd=%p). Tekan F5 untuk membuka panel.",
             static_cast<void*>(device), static_cast<void*>(hwnd));
    return true;
}

void RenderOverlay()
{
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    ImGui::GetIO().MouseDrawCursor = true;

    try
    {
        g.browser->Draw();
    }
    catch (const std::exception& ex)
    {
        SATF_LOG("Exception di UI: %s", ex.what());
    }

    ImGui::Render();
    ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());

    // Tombol [X] di jendela menutup panel -> lepaskan kunci input.
    if (!g.browser->IsOpen() && InputManager::Get().IsUiActive())
        SetOverlayVisible(false);
}

void OnEndScene(IDirect3DDevice9* device)
{
    if (g.stopRequested.load(std::memory_order_acquire) || device == nullptr)
        return;

    if (!g.imguiReady)
    {
        if (g.imguiInitFailed)
            return;
        if (!InitImGui(device))
        {
            if (++g.initAttempts >= kMaxImGuiInitAttempts)
            {
                g.imguiInitFailed = true;
                SATF_LOG("Inisialisasi ImGui gagal %d kali, overlay dinonaktifkan", g.initAttempts);
            }
            return;
        }
    }

    if (device != g.device)
        return;

    // Panel tertutup -> nol biaya per frame.
    if (!g.browser || !g.browser->IsOpen())
        return;

    if (DeviceResources::IsDeviceLost())
        return;
    if (device->TestCooperativeLevel() != D3D_OK)
        return;
    if (!IsBackBufferBound(device))
        return;

    RenderOverlay();
}

void OnPreReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS*)
{
    if (!g.imguiReady || device != g.device)
        return;

    // Semua resource D3DPOOL_DEFAULT wajib dilepas sebelum Reset, kalau tidak Reset gagal
    // (D3DERR_INVALIDCALL) dan game crash / layar hitam setelah Alt-Tab.
    // NotifyLost() memanggil TextureManager::OnDeviceLost() (atlas D3DPOOL_DEFAULT dilepas).
    ImGui_ImplDX9_InvalidateDeviceObjects();
    DeviceResources::NotifyLost();
    SATF_LOG("Device Reset: resource dilepas");
}

void OnPostReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS*, HRESULT hr)
{
    if (!g.imguiReady || device != g.device)
        return;

    if (FAILED(hr))
    {
        // Reset gagal (masih minimize). Resource dibuat ulang pada Reset berikutnya yang sukses.
        SATF_LOG("Device Reset gagal (0x%08lX), menunggu Reset berikutnya", static_cast<unsigned long>(hr));
        return;
    }

    // NotifyReset() memanggil TextureManager::OnDeviceReset() (atlas dibuat ulang secara lazy).
    ImGui_ImplDX9_CreateDeviceObjects();
    DeviceResources::NotifyReset(device);
    SATF_LOG("Device Reset sukses: resource dibuat ulang");
}

DWORD WINAPI BootstrapThread(LPVOID)
{
    logger::Init(paths::Join(paths::GetGameDirectory(), "SAMPTextureFinder.log"));
    SATF_LOG("%s v%s dimuat", kName, kVersion);

    // 1. Tunggu exe ter-unpack lalu validasi versi (maks 60 detik).
    bool supported = false;
    for (int i = 0; i < 600 && !g.stopRequested.load(); ++i)
    {
        if (game::IsGtaSa10US())
        {
            supported = true;
            break;
        }
        if (game::IsGtaSa10EU())
        {
            SATF_LOG("GTA SA 1.0 EU terdeteksi. Plugin ini hanya untuk 1.0 US, dinonaktifkan.");
            return 0;
        }
        Sleep(100);
    }
    if (!supported)
    {
        SATF_LOG("Versi gta_sa.exe bukan 1.0 US, plugin dinonaktifkan.");
        return 0;
    }
    SATF_LOG("GTA SA 1.0 US terdeteksi");

    // 2. Tunggu RenderWare membuat device D3D9.
    while (!g.stopRequested.load())
    {
        IDirect3DDevice9* device = nullptr;
        if (mem::ReadValue(game::kRwD3D9Device, device) && device != nullptr)
            break;
        Sleep(100);
    }
    if (g.stopRequested.load())
        return 0;

    // Beri waktu SA-MP / mod lain menyelesaikan hook-nya.
    Sleep(1500);
    if (g.stopRequested.load())
        return 0;

    // 3. Data: muat samp_tex_cache.bin bila valid, jika tidak scan di std::thread latar belakang.
    TextureScanner::Get().Start(paths::GetGameDirectory());

    // 4. Hook D3D9.
    D3D9Callbacks callbacks;
    callbacks.onEndScene  = &OnEndScene;
    callbacks.onPreReset  = &OnPreReset;
    callbacks.onPostReset = &OnPostReset;
    if (!D3D9Hook::Install(callbacks))
        SATF_LOG("Gagal memasang hook D3D9, plugin tidak aktif");

    return 0;
}

} // namespace

void Start(HMODULE module)
{
    g.module = module;
    g.bootstrapThread = CreateThread(nullptr, 0, &BootstrapThread, nullptr, 0, nullptr);
}

void Stop(bool processTerminating)
{
    g.stopRequested.store(true, std::memory_order_release);

    if (g.bootstrapThread != nullptr)
    {
        CloseHandle(g.bootstrapThread);
        g.bootstrapThread = nullptr;
    }

    // Selalu dipanggil (juga saat proses berakhir) agar std::thread scanner / worker thumbnail
    // tidak pernah dihancurkan dalam keadaan joinable (std::terminate). Tidak ada join di bawah
    // loader lock, jadi tidak ada deadlock.
    TextureScanner::Get().Shutdown(processTerminating);

    // Game keluar (/q, Alt+F4, menu Quit): ExitProcess sudah mematikan thread lain dan device
    // D3D bisa jadi sudah hancur. Menyentuh D3D/ImGui/WndProc di sini justru bisa crash,
    // jadi hanya thread yang dilepas; memori dan handle dibereskan OS.
    if (processTerminating)
    {
        TextureManager::Get().Shutdown(true);
        SATF_LOG("Game keluar, plugin dilepas");
        return;
    }

    // Unload manual (FreeLibrary): bersihkan semuanya dalam urutan aman.
    // 1. Hook D3D9 dilepas dulu -> tidak ada EndScene/Reset baru yang masuk ke kode kita.
    D3D9Hook::Uninstall();
    // 2. WndProc dikembalikan + patch kamera di-restore.
    InputManager::Get().Uninstall();
    // 3. UI (memegang referensi ke provider) dihancurkan sebelum provider.
    g.browser.reset();
    g.thumbnails = nullptr;
    // 4. Worker thumbnail dihentikan, atlas IDirect3DTexture9 di-Release.
    TextureManager::Get().Shutdown(false);
    g.nullThumbnails.reset();
    // 5. ImGui (font texture, vertex/index buffer) dilepas.
    DestroyImGui();
    g.device = nullptr;
    g.hwnd   = nullptr;
    SATF_LOG("Plugin dihentikan");
    logger::Shutdown();
}

void SetOverlayVisible(bool visible)
{
    if (!g.imguiReady || !g.browser)
        return;

    g.browser->SetOpen(visible);
    InputManager::Get().SetUiActive(visible);

    if (!visible)
        ImGui::GetIO().MouseDrawCursor = false;
}

bool IsOverlayVisible()
{
    return g.browser != nullptr && g.browser->IsOpen();
}

} // namespace satf::Plugin
