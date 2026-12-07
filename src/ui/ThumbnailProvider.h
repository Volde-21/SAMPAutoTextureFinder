#pragma once
#include "data/TextureTypes.h"

#include <imgui.h>

namespace satf {

struct ThumbnailView
{
    ImTextureID texture = 0;
    ImVec2      uv0     = ImVec2(0.0f, 0.0f);
    ImVec2      uv1     = ImVec2(1.0f, 1.0f);
};

enum class ThumbState : uint8_t
{
    Unavailable, // tidak ada preview (mis. TXD tidak ditemukan)
    Pending,     // sedang antre ekstraksi (frame-budgeted)
    Ready        // view valid untuk digambar frame ini
};

// Antarmuka penyedia thumbnail. Implementasi nyata (Dynamic Atlas + LRU + konverter
// RwTexture DXT1/3/5/BGRA) dibuat di TAHAP 3. Semua method dipanggil di thread render.
class IThumbnailProvider
{
public:
    virtual ~IThumbnailProvider() = default;

    // Dipanggil sekali per frame UI sebelum kartu digambar (reset budget ekstraksi).
    virtual void BeginFrame() = 0;

    // Meminta thumbnail untuk entri yang terlihat. Tidak boleh blocking.
    virtual ThumbState Acquire(const TextureEntry& entry, ThumbnailView& out) = 0;
};

// Provider TAHAP 1: tidak menghasilkan gambar, kartu menampilkan placeholder kotak-kotak.
class NullThumbnailProvider final : public IThumbnailProvider
{
public:
    void BeginFrame() override {}

    ThumbState Acquire(const TextureEntry&, ThumbnailView&) override
    {
        return ThumbState::Unavailable;
    }
};

} // namespace satf
