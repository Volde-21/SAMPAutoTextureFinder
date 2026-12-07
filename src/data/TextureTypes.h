#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace satf {

enum class TexCategory : uint8_t
{
    Walls = 0,
    Floors,
    Concrete,
    Doors,
    Wood,
    Sky,
    Water,
    Signs,
    ServerDL, // tekstur custom hasil download server SA-MP 0.3.DL (SAMP\cache)
    Other,
    Count
};

constexpr int kCategoryCount = static_cast<int>(TexCategory::Count);

// Model ID untuk tekstur 0.3.DL yang model-nya belum diketahui.
constexpr int32_t kUnknownModelId = -1;

const char* CategoryName(TexCategory category);

// Klasifikasi otomatis berdasarkan kata kunci pada nama tekstur, lalu nama TXD.
// Tidak pernah mengembalikan ServerDL (kategori itu diberikan eksplisit oleh scanner).
TexCategory ClassifyTexture(std::string_view txdName, std::string_view textureName);

struct TextureEntry
{
    int32_t     modelId = 0;
    std::string txdName;
    std::string textureName;
    std::string source;        // kosong = GTA SA standar; selain itu mis. folder server 0.3.DL
    TexCategory category = TexCategory::Other;
    std::string searchKey;     // "<id> <txd> <tex> <source>" lowercase untuk pencarian cepat
    uint64_t    dedupeKey = 0; // hash(txd lower + tex lower) untuk "Hide Duplicates"
};

TextureEntry MakeTextureEntry(int32_t modelId, std::string txdName, std::string textureName);
TextureEntry MakeTextureEntry(int32_t modelId, std::string txdName, std::string textureName, TexCategory category,
                              std::string source = std::string());

std::string ToLowerAscii(std::string_view text);

constexpr uint64_t kFnvOffset64 = 14695981039346656037ull;
uint64_t Fnv1a64(std::string_view text, uint64_t seed = kFnvOffset64);

// SetObjectMaterial(CreateObject(...), 0, <ModelID>, "<TXDName>", "<TextureName>", 0xFFFFFFFF);
std::string BuildPawnSnippet(const TextureEntry& entry);

// /edittexture 0 <ModelID> <TXDName> <TextureName>
std::string BuildEditTextureCommand(const TextureEntry& entry);

} // namespace satf
