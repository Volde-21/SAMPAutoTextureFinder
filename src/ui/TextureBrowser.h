#pragma once
#include "data/TextureDatabase.h"
#include "ui/ThumbnailProvider.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace satf {

// Panel utama (gaya textures.xyin.ws): search, kategori, show entries, hide duplicates,
// grid kartu + pagination. Hasil filter dan isi halaman di-cache, hanya dihitung ulang
// saat parameter berubah sehingga tidak ada kerja berat per frame.
class TextureBrowser
{
public:
    TextureBrowser(TextureDatabase& database, IThumbnailProvider& thumbnails);

    void SetOpen(bool open);
    bool IsOpen() const { return open_; }

    // Dipanggil saat tombol "Re-Scan Textures" ditekan (thread render).
    void SetRescanHandler(std::function<void()> handler) { onRescan_ = std::move(handler); }

    // Dipanggil di antara ImGui::NewFrame() dan ImGui::Render().
    void Draw();

private:
    struct CardCache
    {
        uint32_t    entryIndex = 0;
        std::string idLabel;
        std::string txdLabel;
        std::string texLabel;
        bool        txdTruncated = false;
        bool        texTruncated = false;
    };

    static constexpr float kCardWidth   = 220.0f;
    static constexpr float kThumbSize   = 128.0f;
    static constexpr float kCardPadding = 8.0f;
    static constexpr int   kPerPageOptions[4] = {10, 20, 50, 100};

    void SyncWithDatabase();
    void RebuildFilter();
    void RebuildPageCache();
    void ClampPage();
    void ResetToFirstPage();

    int   PerPage() const;
    int   TotalPages() const;
    float CardHeight() const;

    void DrawStatusLine();
    void DrawToolbar();
    void DrawGrid(float height);
    void DrawCard(const CardCache& card, float cardHeight);
    void DrawFooter();
    void DrawPagination();
    void DrawToast();

    void ShowToast(std::string message, bool isError, double seconds = 2.0);
    void OnCopyPawn(const TextureEntry& entry);
    void OnCopyCommand(const TextureEntry& entry);
    void OnApply(const TextureEntry& entry);

    // Model ID manual untuk entri 0.3.DL (ID asli -1). kUnknownModelId = belum diisi.
    static uint64_t ManualKey(const TextureEntry& entry);
    int32_t         EffectiveModelId(const TextureEntry& entry) const;
    TextureEntry    WithEffectiveModelId(const TextureEntry& entry) const;

    TextureDatabase&      db_;
    IThumbnailProvider&   thumbs_;
    std::function<void()> onRescan_;

    bool open_        = false;
    bool focusSearch_ = false;
    bool scrollToTop_ = false;

    char search_[128]   = {};
    int  categoryIndex_ = 0; // 0 = semua kategori, 1.. = TexCategory + 1
    int  perPageIndex_  = 1; // default 20
    bool hideDuplicates_ = false;
    int  page_           = 0;

    std::shared_ptr<const TextureList>  snapshot_;
    uint64_t                            snapshotGeneration_ = ~0ull;
    std::array<int, kCategoryCount + 1> categoryCounts_{};

    std::vector<uint32_t>  filtered_;
    std::vector<CardCache> pageCache_;
    bool                   filterDirty_    = true;
    bool                   pageCacheDirty_ = true;

    std::unordered_map<uint64_t, int32_t> manualModelIds_;

    ImVec2      panelPos_  = ImVec2(0.0f, 0.0f);
    ImVec2      panelSize_ = ImVec2(0.0f, 0.0f);

    std::string toastMessage_;
    bool        toastError_ = false;
    double      toastUntil_ = 0.0;
};

} // namespace satf
