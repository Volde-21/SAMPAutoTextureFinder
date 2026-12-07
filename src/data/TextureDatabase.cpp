#include "data/TextureDatabase.h"
#include "core/Log.h"

#include <cstdio>
#include <utility>

namespace satf {

TextureDatabase& TextureDatabase::Get()
{
    static TextureDatabase instance;
    return instance;
}

TextureDatabase::TextureDatabase()
    : list_(std::make_shared<const TextureList>())
{
    status_.state   = DbState::Empty;
    status_.message = "Menunggu scanner...";
}

std::shared_ptr<const TextureList> TextureDatabase::Snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return list_;
}

void TextureDatabase::Publish(std::vector<TextureEntry> entries, bool isDemo)
{
    auto list     = std::make_shared<TextureList>();
    list->entries = std::move(entries);
    list->isDemo  = isDemo;
    const size_t count = list->entries.size();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        list_ = std::move(list);
    }
    generation_.fetch_add(1, std::memory_order_acq_rel);
    SATF_LOG("TextureDatabase: %u entri dipublikasikan%s", static_cast<unsigned>(count), isDemo ? " (DEMO)" : "");
}

void TextureDatabase::SetStatus(DbState state, float progress, std::string message)
{
    std::lock_guard<std::mutex> lock(mutex_);
    status_.state    = state;
    status_.progress = progress;
    status_.message  = std::move(message);
}

DbStatus TextureDatabase::Status() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void TextureDatabase::LoadDemoData()
{
    static const char* const kStems[] = {
        "brick_wall",   "plaster_wall", "stucco_wall", "floor_tiles", "carpet_floor", "parquet_floor",
        "concrete_slab", "cement_rough", "asphalt_road", "door_metal", "garage_door", "wood_planks",
        "oak_board",    "sky_day",      "clouds_dusk", "water_sea",   "pool_water",   "sign_shop",
        "billboard_ad", "metal_grate",  "glass_window", "roof_metal",
    };
    constexpr int kStemCount  = static_cast<int>(sizeof(kStems) / sizeof(kStems[0]));
    constexpr int kEntryCount = 240;

    std::vector<TextureEntry> entries;
    entries.reserve(kEntryCount);

    // Kombinasi (txd, tex) berulang tiap 132 entri dengan model ID berbeda,
    // sehingga fitur "Hide Duplicates" bisa diuji.
    for (int i = 0; i < kEntryCount; ++i)
    {
        char txd[32];
        std::snprintf(txd, sizeof(txd), "demo_pack_%02d", i % 12);
        char tex[48];
        std::snprintf(tex, sizeof(tex), "%s_%d", kStems[i % kStemCount], i % 3);
        entries.push_back(MakeTextureEntry(90000 + i, txd, tex));
    }

    Publish(std::move(entries), true);
    SetStatus(DbState::Ready, 1.0f, "DEMO data (TAHAP 1) - scanner asli aktif di TAHAP 2");
}

} // namespace satf
