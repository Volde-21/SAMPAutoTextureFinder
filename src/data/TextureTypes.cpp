#include "data/TextureTypes.h"

#include <cstdio>
#include <utility>

namespace satf {

namespace {

struct CategoryRule
{
    TexCategory        category;
    const char* const* keywords;
    size_t             count;
};

// Urutan aturan = prioritas. Kategori spesifik dicek lebih dulu daripada yang umum.
constexpr const char* kSkyKeywords[]      = {"sky", "cloud", "horizon", "sunset", "stars"};
constexpr const char* kWaterKeywords[]    = {"water", "wave", "sea", "pool", "lake", "river", "ocean"};
constexpr const char* kSignKeywords[]     = {"sign", "logo", "poster", "billboard", "neon", "advert", "banner", "label", "menu"};
constexpr const char* kDoorKeywords[]     = {"door", "gate", "garage", "shutter", "hatch"};
constexpr const char* kWoodKeywords[]     = {"wood", "plank", "timber", "oak", "pine", "crate", "barn", "bark", "log_"};
constexpr const char* kFloorKeywords[]    = {"floor", "carpet", "tile", "parquet", "lino", "rug", "mat_", "lobby"};
constexpr const char* kConcreteKeywords[] = {"concrete", "conc", "cement", "pavement", "pave", "asphalt", "road", "tarmac", "kerb", "curb", "sidewalk"};
constexpr const char* kWallKeywords[]     = {"wall", "brick", "plaster", "stucco", "facade", "panel", "stone", "block"};

#define SATF_RULE(cat, arr) CategoryRule{cat, arr, sizeof(arr) / sizeof(arr[0])}
const CategoryRule kRules[] = {
    SATF_RULE(TexCategory::Sky, kSkyKeywords),
    SATF_RULE(TexCategory::Water, kWaterKeywords),
    SATF_RULE(TexCategory::Signs, kSignKeywords),
    SATF_RULE(TexCategory::Doors, kDoorKeywords),
    SATF_RULE(TexCategory::Wood, kWoodKeywords),
    SATF_RULE(TexCategory::Floors, kFloorKeywords),
    SATF_RULE(TexCategory::Concrete, kConcreteKeywords),
    SATF_RULE(TexCategory::Walls, kWallKeywords),
};
#undef SATF_RULE

bool MatchRules(const std::string& lowerText, TexCategory& out)
{
    for (const CategoryRule& rule : kRules)
    {
        for (size_t i = 0; i < rule.count; ++i)
        {
            if (lowerText.find(rule.keywords[i]) != std::string::npos)
            {
                out = rule.category;
                return true;
            }
        }
    }
    return false;
}

} // namespace

const char* CategoryName(TexCategory category)
{
    switch (category)
    {
    case TexCategory::Walls:    return "Walls";
    case TexCategory::Floors:   return "Floors";
    case TexCategory::Concrete: return "Concrete";
    case TexCategory::Doors:    return "Doors";
    case TexCategory::Wood:     return "Wood";
    case TexCategory::Sky:      return "Sky";
    case TexCategory::Water:    return "Water";
    case TexCategory::Signs:    return "Signs";
    case TexCategory::ServerDL: return "0.3.DL Server";
    case TexCategory::Other:    return "Other";
    default:                    return "Other";
    }
}

std::string ToLowerAscii(std::string_view text)
{
    std::string result(text);
    for (char& ch : result)
    {
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    }
    return result;
}

uint64_t Fnv1a64(std::string_view text, uint64_t seed)
{
    uint64_t hash = seed;
    for (const unsigned char ch : text)
    {
        hash ^= ch;
        hash *= 1099511628211ull;
    }
    return hash;
}

TexCategory ClassifyTexture(std::string_view txdName, std::string_view textureName)
{
    TexCategory category = TexCategory::Other;
    if (MatchRules(ToLowerAscii(textureName), category))
        return category;
    if (MatchRules(ToLowerAscii(txdName), category))
        return category;
    return TexCategory::Other;
}

TextureEntry MakeTextureEntry(int32_t modelId, std::string txdName, std::string textureName, TexCategory category,
                              std::string source)
{
    TextureEntry entry;
    entry.modelId  = modelId;
    entry.category = category;

    const std::string lowerTxd = ToLowerAscii(txdName);
    const std::string lowerTex = ToLowerAscii(textureName);

    entry.searchKey.reserve(16 + lowerTxd.size() + lowerTex.size() + source.size());
    entry.searchKey += std::to_string(modelId);
    entry.searchKey += ' ';
    entry.searchKey += lowerTxd;
    entry.searchKey += ' ';
    entry.searchKey += lowerTex;
    if (!source.empty())
    {
        entry.searchKey += ' ';
        entry.searchKey += ToLowerAscii(source);
    }

    entry.dedupeKey = Fnv1a64(lowerTex, Fnv1a64("\x1f", Fnv1a64(lowerTxd)));

    entry.txdName     = std::move(txdName);
    entry.textureName = std::move(textureName);
    entry.source      = std::move(source);
    return entry;
}

TextureEntry MakeTextureEntry(int32_t modelId, std::string txdName, std::string textureName)
{
    const TexCategory category = ClassifyTexture(txdName, textureName);
    return MakeTextureEntry(modelId, std::move(txdName), std::move(textureName), category);
}

std::string BuildPawnSnippet(const TextureEntry& entry)
{
    char buffer[512];
    std::snprintf(buffer, sizeof(buffer),
                  "SetObjectMaterial(CreateObject(...), 0, %d, \"%s\", \"%s\", 0xFFFFFFFF);",
                  static_cast<int>(entry.modelId), entry.txdName.c_str(), entry.textureName.c_str());
    return buffer;
}

std::string BuildEditTextureCommand(const TextureEntry& entry)
{
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer), "/edittexture 0 %d %s %s",
                  static_cast<int>(entry.modelId), entry.txdName.c_str(), entry.textureName.c_str());
    return buffer;
}

} // namespace satf
