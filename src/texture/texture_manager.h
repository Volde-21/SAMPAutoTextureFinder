#pragma once
#include "hook/DeviceResources.h"
#include "scanner/scanner.h"
#include "ui/ThumbnailProvider.h"

#include <windows.h>
#include <d3d9.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// =====================================================================================
//  SA-MP Auto Texture Finder - TAHAP 3: Texture Manager
//
//  - Direct TXD Raster Reader: piksel dibaca langsung dari file (.img offset/size, file
//    lepas modloader, file cache SAMP\cache 0.3.DL), TIDAK lewat CTxdStore, sehingga
//    streaming memory GTA SA tidak tersentuh sama sekali.
//  - Dekoder DXT1/DXT3/DXT5, BGRA/BGRX 32-bit, 565/1555/4444/L8/A8L8/PAL8 -> RGBA,
//    lalu downscale (box + bilinear) ke 128x128. Mip level terdekat dipilih agar I/O kecil.
//  - Dynamic Atlas: maks 4 x IDirect3DTexture9 2048x2048 (16x16 = 256 slot @128px per atlas,
//    total 1024 slot). Atlas dibuat lazy (hanya bila dibutuhkan).
//  - LRU: slot yang paling lama tidak terlihat ditimpa; objek texture D3D9 tidak dihapus.
//  - Worker thread: baca disk + dekompresi. Render thread: upload LockRect/UnlockRect
//    maksimal kUploadsPerFrame (2) per frame.
//  - Alt-Tab: D3DPOOL_DEFAULT (dynamic) dilepas di OnDeviceLost() dan slot dikosongkan
//    (gambar di-decode ulang saat dibutuhkan); bila GPU tidak mendukung dynamic texture,
//    dipakai D3DPOOL_MANAGED yang otomatis selamat dari Reset.
// =====================================================================================

namespace satf {

class TextureManager final : public IThumbnailProvider, public IDeviceResource
{
public:
    static constexpr int kThumbSize        = 128;
    static constexpr int kAtlasSize        = 2048;
    static constexpr int kSlotsPerRow      = kAtlasSize / kThumbSize;      // 16
    static constexpr int kSlotsPerAtlas    = kSlotsPerRow * kSlotsPerRow;  // 256
    static constexpr int kMaxAtlases       = 4;
    static constexpr int kMaxSlots         = kSlotsPerAtlas * kMaxAtlases; // 1024
    static constexpr int kUploadsPerFrame  = 2;
    static constexpr size_t kMaxQueue      = 256;
    static constexpr size_t kMaxCompleted  = 16;
    static constexpr size_t kMaxFailedKeys = 50000;

    struct Stats
    {
        int    atlases     = 0;
        int    usedSlots   = 0;
        size_t queued      = 0;
        size_t completed   = 0;
        size_t failed      = 0;
        bool   defaultPool = false;
    };

    static TextureManager& Get();

    // Thread render, setelah ImGui siap. Mendaftar ke DeviceResources dan menyalakan worker.
    bool Initialize(IDirect3DDevice9* device);

    // DllMain detach. processTerminating = true -> jangan sentuh D3D (OS yang membereskan).
    void Shutdown(bool processTerminating);

    bool IsInitialized() const { return initialized_; }
    Stats GetStats() const;

    // IThumbnailProvider (thread render)
    void       BeginFrame() override;
    ThumbState Acquire(const TextureEntry& entry, ThumbnailView& out) override;

    // IDeviceResource (dipanggil dari hook IDirect3DDevice9::Reset lewat DeviceResources)
    void OnDeviceLost() override;
    void OnDeviceReset(IDirect3DDevice9* device) override;

    ~TextureManager() override;

private:
    struct Request
    {
        uint64_t    key        = 0;
        uint64_t    generation = 0;
        std::string locationKey;  // lower(txd) atau "dl:<server>/<file>"
        std::string textureLower; // nama tekstur lowercase
    };

    struct Result
    {
        uint64_t             key        = 0;
        uint64_t             generation = 0;
        bool                 ok         = false;
        std::vector<uint8_t> rgba; // kThumbSize * kThumbSize * 4 (R,G,B,A)
    };

    struct Slot
    {
        uint64_t                 key  = 0;
        bool                     used = false;
        std::list<int>::iterator lruIt;
    };

    struct TxdLocation
    {
        int         archive = -1; // index arsip IMG, -1 = file lepas
        uint64_t    offset  = 0;
        uint32_t    size    = 0;
        std::string path;
    };

    TextureManager() = default;
    TextureManager(const TextureManager&)            = delete;
    TextureManager& operator=(const TextureManager&) = delete;

    // --- render thread ---
    bool CreateAtlas();
    void ReleaseAtlases();
    void ResetSlotMapping();
    int  AllocateSlot(uint64_t key);
    void FreeSlot(int slot);
    void Touch(int slot);
    bool UploadToSlot(int slot, const uint8_t* rgba);
    void FillView(int slot, ThumbnailView& out) const;
    void HandleGenerationChange(uint64_t generation);

    // --- worker thread ---
    void WorkerMain();
    bool LoadThumbnail(const Request& request, std::vector<uint8_t>& rgbaOut);
    void BuildIndex(uint64_t generation);

    // State render thread
    bool                initialized_     = false;
    bool                deviceLost_      = false;
    bool                useDefaultPool_  = false;
    IDirect3DDevice9*   device_          = nullptr;
    std::array<IDirect3DTexture9*, kMaxAtlases> atlases_{};
    int                 atlasCount_      = 0;
    std::vector<Slot>   slots_;
    std::list<int>      lru_;            // depan = paling baru dilihat
    std::vector<int>    freeSlots_;
    std::unordered_map<uint64_t, int> keyToSlot_;
    std::unordered_set<uint64_t>      pending_;
    std::unordered_set<uint64_t>      failed_;
    std::vector<Request>              frameRequests_;
    uint64_t            generation_      = ~0ull;

    // Antrean bersama (dilindungi mutex_)
    mutable std::mutex      mutex_;
    std::condition_variable cv_;
    std::deque<Request>     queue_;
    std::deque<Result>      completed_;
    bool                    stop_ = false;

    // Worker
    std::thread       worker_;
    std::atomic<bool> workerExited_{true};

    // State worker thread
    std::vector<std::unique_ptr<ImgArchive>>     archives_;
    std::unordered_map<std::string, TxdLocation> index_;
    uint64_t                                     indexGeneration_ = ~0ull;
};

} // namespace satf
