#include "texture/texture_manager.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/StringUtil.h"
#include "data/TextureDatabase.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <utility>

namespace satf {

// =====================================================================================
//  Bagian 1: Direct TXD Raster Reader + Dekoder (tanpa library eksternal)
// =====================================================================================
namespace {

constexpr int      kThumb        = TextureManager::kThumbSize;
constexpr uint32_t kRasterHeader = 88;   // ukuran header Texture Native D3D8/D3D9
constexpr int      kMaxDimension = 4096;
constexpr uint32_t kMaxLevelBytes = 64u * 1024u * 1024u;

constexpr uint32_t kPlatformD3D8 = 8;
constexpr uint32_t kPlatformD3D9 = 9;

constexpr uint32_t kRasterPal8 = 0x2000;
constexpr uint32_t kRasterPal4 = 0x4000;

constexpr uint32_t MakeFourCC(char a, char b, char c, char d)
{
    return static_cast<uint32_t>(static_cast<uint8_t>(a)) | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16) | (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

enum class PixelFormat
{
    Unknown,
    DXT1,
    DXT3,
    DXT5,
    BGRA8888,
    BGRX8888,
    RGB565,
    ARGB1555,
    XRGB1555,
    ARGB4444,
    L8,
    A8L8,
    PAL8
};

struct RasterInfo
{
    uint32_t    platform     = 0;
    char        name[33]     = {};
    uint32_t    rasterFormat = 0;
    uint32_t    d3dFormat    = 0; // D3D9: D3DFORMAT, D3D8: hasAlpha
    uint16_t    width        = 0;
    uint16_t    height       = 0;
    uint8_t     depth        = 0;
    uint8_t     numLevels    = 0;
    uint8_t     rasterType   = 0;
    uint8_t     compression  = 0; // D3D8: tipe DXT, D3D9: bitfield (bit3 = compressed)
    PixelFormat format       = PixelFormat::Unknown;
};

struct Chunk
{
    uint32_t type = 0;
    uint32_t size = 0;
};

bool ReadChunk(const FileReader& reader, uint64_t base, uint32_t limit, uint32_t pos, Chunk& out)
{
    if (pos > limit || limit - pos < 12)
        return false;
    uint32_t raw[3] = {};
    if (!reader.ReadAt(base + pos, raw, 12))
        return false;
    out.type = raw[0];
    out.size = raw[1];
    return true;
}

PixelFormat ResolveFormat(const RasterInfo& info)
{
    if ((info.rasterFormat & kRasterPal4) != 0)
        return PixelFormat::Unknown; // PAL4 jarang di SA, tidak didukung
    if ((info.rasterFormat & kRasterPal8) != 0)
        return PixelFormat::PAL8;

    if (info.platform == kPlatformD3D9)
    {
        switch (info.d3dFormat)
        {
        case MakeFourCC('D', 'X', 'T', '1'): return PixelFormat::DXT1;
        case MakeFourCC('D', 'X', 'T', '2'):
        case MakeFourCC('D', 'X', 'T', '3'): return PixelFormat::DXT3;
        case MakeFourCC('D', 'X', 'T', '4'):
        case MakeFourCC('D', 'X', 'T', '5'): return PixelFormat::DXT5;
        case 21: return PixelFormat::BGRA8888; // D3DFMT_A8R8G8B8
        case 22: return PixelFormat::BGRX8888; // D3DFMT_X8R8G8B8
        case 23: return PixelFormat::RGB565;   // D3DFMT_R5G6B5
        case 24: return PixelFormat::XRGB1555; // D3DFMT_X1R5G5B5
        case 25: return PixelFormat::ARGB1555; // D3DFMT_A1R5G5B5
        case 26: return PixelFormat::ARGB4444; // D3DFMT_A4R4G4B4
        case 41: return PixelFormat::PAL8;     // D3DFMT_P8
        case 50: return PixelFormat::L8;       // D3DFMT_L8
        case 51: return PixelFormat::A8L8;     // D3DFMT_A8L8
        default: return PixelFormat::Unknown;
        }
    }

    if (info.platform == kPlatformD3D8)
    {
        switch (info.compression)
        {
        case 1: return PixelFormat::DXT1;
        case 2:
        case 3: return PixelFormat::DXT3;
        case 4:
        case 5: return PixelFormat::DXT5;
        default: break;
        }
        switch (info.rasterFormat & 0x0F00)
        {
        case 0x0100: return PixelFormat::ARGB1555;
        case 0x0200: return PixelFormat::RGB565;
        case 0x0300: return PixelFormat::ARGB4444;
        case 0x0400: return PixelFormat::L8;
        case 0x0500: return PixelFormat::BGRA8888;
        case 0x0600: return PixelFormat::BGRX8888;
        case 0x0A00: return PixelFormat::XRGB1555;
        default:     return PixelFormat::Unknown;
        }
    }

    return PixelFormat::Unknown;
}

uint32_t LevelByteSize(PixelFormat format, int width, int height)
{
    const uint32_t w  = static_cast<uint32_t>(std::max(1, width));
    const uint32_t h  = static_cast<uint32_t>(std::max(1, height));
    const uint32_t bw = std::max(1u, (w + 3) / 4);
    const uint32_t bh = std::max(1u, (h + 3) / 4);

    switch (format)
    {
    case PixelFormat::DXT1:     return bw * bh * 8;
    case PixelFormat::DXT3:
    case PixelFormat::DXT5:     return bw * bh * 16;
    case PixelFormat::BGRA8888:
    case PixelFormat::BGRX8888: return w * h * 4;
    case PixelFormat::RGB565:
    case PixelFormat::ARGB1555:
    case PixelFormat::XRGB1555:
    case PixelFormat::ARGB4444:
    case PixelFormat::A8L8:     return w * h * 2;
    case PixelFormat::L8:
    case PixelFormat::PAL8:     return w * h;
    default:                    return 0;
    }
}

inline uint8_t Expand5(uint32_t v) { return static_cast<uint8_t>((v << 3) | (v >> 2)); }
inline uint8_t Expand6(uint32_t v) { return static_cast<uint8_t>((v << 2) | (v >> 4)); }
inline uint8_t Expand4(uint32_t v) { return static_cast<uint8_t>(v * 17); }

void Decode565(uint16_t c, uint8_t* rgb)
{
    rgb[0] = Expand5((c >> 11) & 0x1F);
    rgb[1] = Expand6((c >> 5) & 0x3F);
    rgb[2] = Expand5(c & 0x1F);
}

// Blok warna DXT (8 byte) -> 16 piksel RGBA.
void DecodeColorBlock(const uint8_t* block, bool dxt1Mode, uint8_t out[16][4])
{
    const uint16_t c0 = static_cast<uint16_t>(block[0] | (block[1] << 8));
    const uint16_t c1 = static_cast<uint16_t>(block[2] | (block[3] << 8));

    uint8_t palette[4][4] = {};
    Decode565(c0, palette[0]);
    Decode565(c1, palette[1]);
    palette[0][3] = 255;
    palette[1][3] = 255;

    if (!dxt1Mode || c0 > c1)
    {
        for (int i = 0; i < 3; ++i)
        {
            palette[2][i] = static_cast<uint8_t>((2 * palette[0][i] + palette[1][i]) / 3);
            palette[3][i] = static_cast<uint8_t>((palette[0][i] + 2 * palette[1][i]) / 3);
        }
        palette[2][3] = 255;
        palette[3][3] = 255;
    }
    else
    {
        for (int i = 0; i < 3; ++i)
            palette[2][i] = static_cast<uint8_t>((palette[0][i] + palette[1][i]) / 2);
        palette[2][3] = 255;
        palette[3][0] = palette[3][1] = palette[3][2] = 0;
        palette[3][3] = 0; // transparan (DXT1 1-bit alpha)
    }

    const uint32_t indices = static_cast<uint32_t>(block[4]) | (static_cast<uint32_t>(block[5]) << 8) |
                             (static_cast<uint32_t>(block[6]) << 16) | (static_cast<uint32_t>(block[7]) << 24);
    for (int i = 0; i < 16; ++i)
    {
        const uint32_t index = (indices >> (2 * i)) & 3;
        std::memcpy(out[i], palette[index], 4);
    }
}

// Alpha eksplisit DXT3 (8 byte, 4 bit per piksel).
void DecodeAlphaDxt3(const uint8_t* block, uint8_t out[16][4])
{
    for (int i = 0; i < 16; ++i)
    {
        const uint8_t byte = block[i / 2];
        const uint32_t nibble = (i & 1) ? (byte >> 4) : (byte & 0x0F);
        out[i][3] = Expand4(nibble);
    }
}

// Alpha interpolasi DXT5 (8 byte: a0, a1, 48 bit index 3-bit).
void DecodeAlphaDxt5(const uint8_t* block, uint8_t out[16][4])
{
    uint8_t alpha[8];
    alpha[0] = block[0];
    alpha[1] = block[1];
    if (alpha[0] > alpha[1])
    {
        for (int i = 1; i <= 6; ++i)
            alpha[i + 1] = static_cast<uint8_t>(((7 - i) * alpha[0] + i * alpha[1]) / 7);
    }
    else
    {
        for (int i = 1; i <= 4; ++i)
            alpha[i + 1] = static_cast<uint8_t>(((5 - i) * alpha[0] + i * alpha[1]) / 5);
        alpha[6] = 0;
        alpha[7] = 255;
    }

    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i)
        bits |= static_cast<uint64_t>(block[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i)
        out[i][3] = alpha[(bits >> (3 * i)) & 7];
}

bool DecodeDxt(const uint8_t* data, int width, int height, PixelFormat format, std::vector<uint8_t>& rgba)
{
    rgba.assign(static_cast<size_t>(width) * height * 4, 0);
    const int blocksX    = std::max(1, (width + 3) / 4);
    const int blocksY    = std::max(1, (height + 3) / 4);
    const int blockBytes = (format == PixelFormat::DXT1) ? 8 : 16;

    uint8_t pixels[16][4];
    for (int by = 0; by < blocksY; ++by)
    {
        for (int bx = 0; bx < blocksX; ++bx)
        {
            const uint8_t* block = data + (static_cast<size_t>(by) * blocksX + bx) * blockBytes;
            if (format == PixelFormat::DXT1)
            {
                DecodeColorBlock(block, true, pixels);
            }
            else
            {
                DecodeColorBlock(block + 8, false, pixels);
                if (format == PixelFormat::DXT3)
                    DecodeAlphaDxt3(block, pixels);
                else
                    DecodeAlphaDxt5(block, pixels);
            }

            for (int py = 0; py < 4; ++py)
            {
                const int y = by * 4 + py;
                if (y >= height)
                    break;
                for (int px = 0; px < 4; ++px)
                {
                    const int x = bx * 4 + px;
                    if (x >= width)
                        break;
                    std::memcpy(&rgba[(static_cast<size_t>(y) * width + x) * 4], pixels[py * 4 + px], 4);
                }
            }
        }
    }
    return true;
}

bool DecodeUncompressed(const uint8_t* data, const uint8_t* palette, int width, int height, PixelFormat format,
                        std::vector<uint8_t>& rgba)
{
    const size_t count = static_cast<size_t>(width) * height;
    rgba.assign(count * 4, 0);

    for (size_t i = 0; i < count; ++i)
    {
        uint8_t* out = &rgba[i * 4];
        switch (format)
        {
        case PixelFormat::BGRA8888:
            out[0] = data[i * 4 + 2];
            out[1] = data[i * 4 + 1];
            out[2] = data[i * 4 + 0];
            out[3] = data[i * 4 + 3];
            break;
        case PixelFormat::BGRX8888:
            out[0] = data[i * 4 + 2];
            out[1] = data[i * 4 + 1];
            out[2] = data[i * 4 + 0];
            out[3] = 255;
            break;
        case PixelFormat::RGB565:
        {
            const uint16_t c = static_cast<uint16_t>(data[i * 2] | (data[i * 2 + 1] << 8));
            Decode565(c, out);
            out[3] = 255;
            break;
        }
        case PixelFormat::ARGB1555:
        case PixelFormat::XRGB1555:
        {
            const uint16_t c = static_cast<uint16_t>(data[i * 2] | (data[i * 2 + 1] << 8));
            out[0] = Expand5((c >> 10) & 0x1F);
            out[1] = Expand5((c >> 5) & 0x1F);
            out[2] = Expand5(c & 0x1F);
            out[3] = (format == PixelFormat::XRGB1555 || (c & 0x8000) != 0) ? 255 : 0;
            break;
        }
        case PixelFormat::ARGB4444:
        {
            const uint16_t c = static_cast<uint16_t>(data[i * 2] | (data[i * 2 + 1] << 8));
            out[0] = Expand4((c >> 8) & 0x0F);
            out[1] = Expand4((c >> 4) & 0x0F);
            out[2] = Expand4(c & 0x0F);
            out[3] = Expand4((c >> 12) & 0x0F);
            break;
        }
        case PixelFormat::L8:
            out[0] = out[1] = out[2] = data[i];
            out[3] = 255;
            break;
        case PixelFormat::A8L8:
            out[0] = out[1] = out[2] = data[i * 2];
            out[3] = data[i * 2 + 1];
            break;
        case PixelFormat::PAL8:
            if (palette == nullptr)
                return false;
            std::memcpy(out, palette + static_cast<size_t>(data[i]) * 4, 4); // palette RW = R,G,B,A
            break;
        default:
            return false;
        }
    }
    return true;
}

// Box filter 2x2 (dipakai berulang selama sumber jauh lebih besar dari 128).
void HalveImage(std::vector<uint8_t>& rgba, int& width, int& height)
{
    const int nw = std::max(1, width / 2);
    const int nh = std::max(1, height / 2);
    std::vector<uint8_t> out(static_cast<size_t>(nw) * nh * 4);

    for (int y = 0; y < nh; ++y)
    {
        const int y0 = std::min(y * 2, height - 1);
        const int y1 = std::min(y * 2 + 1, height - 1);
        for (int x = 0; x < nw; ++x)
        {
            const int x0 = std::min(x * 2, width - 1);
            const int x1 = std::min(x * 2 + 1, width - 1);
            for (int c = 0; c < 4; ++c)
            {
                const uint32_t sum = rgba[(static_cast<size_t>(y0) * width + x0) * 4 + c] +
                                     rgba[(static_cast<size_t>(y0) * width + x1) * 4 + c] +
                                     rgba[(static_cast<size_t>(y1) * width + x0) * 4 + c] +
                                     rgba[(static_cast<size_t>(y1) * width + x1) * 4 + c];
                out[(static_cast<size_t>(y) * nw + x) * 4 + c] = static_cast<uint8_t>((sum + 2) / 4);
            }
        }
    }

    rgba.swap(out);
    width  = nw;
    height = nh;
}

// Bilinear ke kThumb x kThumb.
void ResizeToThumb(std::vector<uint8_t> rgba, int width, int height, std::vector<uint8_t>& out)
{
    while (width >= kThumb * 2 || height >= kThumb * 2)
        HalveImage(rgba, width, height);

    out.assign(static_cast<size_t>(kThumb) * kThumb * 4, 0);
    const float scaleX = static_cast<float>(width) / kThumb;
    const float scaleY = static_cast<float>(height) / kThumb;

    for (int dy = 0; dy < kThumb; ++dy)
    {
        float fy = (dy + 0.5f) * scaleY - 0.5f;
        fy = std::clamp(fy, 0.0f, static_cast<float>(height - 1));
        const int   y0 = static_cast<int>(fy);
        const int   y1 = std::min(y0 + 1, height - 1);
        const float ty = fy - static_cast<float>(y0);

        for (int dx = 0; dx < kThumb; ++dx)
        {
            float fx = (dx + 0.5f) * scaleX - 0.5f;
            fx = std::clamp(fx, 0.0f, static_cast<float>(width - 1));
            const int   x0 = static_cast<int>(fx);
            const int   x1 = std::min(x0 + 1, width - 1);
            const float tx = fx - static_cast<float>(x0);

            const uint8_t* p00 = &rgba[(static_cast<size_t>(y0) * width + x0) * 4];
            const uint8_t* p10 = &rgba[(static_cast<size_t>(y0) * width + x1) * 4];
            const uint8_t* p01 = &rgba[(static_cast<size_t>(y1) * width + x0) * 4];
            const uint8_t* p11 = &rgba[(static_cast<size_t>(y1) * width + x1) * 4];
            uint8_t* dst = &out[(static_cast<size_t>(dy) * kThumb + dx) * 4];

            for (int c = 0; c < 4; ++c)
            {
                const float top    = p00[c] + (p10[c] - p00[c]) * tx;
                const float bottom = p01[c] + (p11[c] - p01[c]) * tx;
                const float value  = top + (bottom - top) * ty;
                dst[c] = static_cast<uint8_t>(std::clamp(value + 0.5f, 0.0f, 255.0f));
            }
        }
    }
}

bool ReadRasterInfo(const FileReader& reader, uint64_t base, uint32_t data, RasterInfo& info)
{
    uint8_t raw[kRasterHeader] = {};
    if (!reader.ReadAt(base + data, raw, kRasterHeader))
        return false;

    std::memcpy(&info.platform, raw + 0, 4);
    std::memcpy(info.name, raw + 8, 32);
    info.name[32] = '\0';
    std::memcpy(&info.rasterFormat, raw + 72, 4);
    std::memcpy(&info.d3dFormat, raw + 76, 4);
    std::memcpy(&info.width, raw + 80, 2);
    std::memcpy(&info.height, raw + 82, 2);
    info.depth       = raw[84];
    info.numLevels   = raw[85];
    info.rasterType  = raw[86];
    info.compression = raw[87];
    info.format      = ResolveFormat(info);
    return true;
}

bool NameMatches(const char* name, const std::string& wantedLower)
{
    const std::string_view view = str::Trim(std::string_view(name, std::strlen(name)));
    if (view.size() != wantedLower.size())
        return false;
    for (size_t i = 0; i < view.size(); ++i)
    {
        if (str::ToLower(view[i]) != wantedLower[i])
            return false;
    }
    return true;
}

// Decode satu raster (Texture Native struct di [data, structEnd)) menjadi RGBA 128x128.
bool DecodeRaster(const FileReader& reader, uint64_t base, uint32_t data, uint32_t structEnd, const RasterInfo& info,
                  std::vector<uint8_t>& thumbOut)
{
    if (info.format == PixelFormat::Unknown)
        return false;
    if (info.width == 0 || info.height == 0 || info.width > kMaxDimension || info.height > kMaxDimension)
        return false;

    uint32_t pos = data + kRasterHeader;

    std::vector<uint8_t> palette;
    if (info.format == PixelFormat::PAL8)
    {
        if (structEnd - pos < 1024)
            return false;
        palette.resize(1024);
        if (!reader.ReadAt(base + pos, palette.data(), 1024))
            return false;
        pos += 1024;
    }

    // Pilih mip level terkecil yang masih >= 128 px (I/O dan dekompresi minimal).
    int width  = info.width;
    int height = info.height;
    const int levels = std::max<int>(1, info.numLevels);

    for (int level = 0; level < levels; ++level)
    {
        if (structEnd < pos || structEnd - pos < 4)
            return false;
        uint32_t dataSize = 0;
        if (!reader.ReadAt(base + pos, &dataSize, 4))
            return false;
        pos += 4;
        if (dataSize > structEnd - pos)
            return false;

        const int  nextWidth  = std::max(1, width / 2);
        const int  nextHeight = std::max(1, height / 2);
        const bool useNext    = (level + 1 < levels) && std::max(nextWidth, nextHeight) >= kThumb;
        if (useNext)
        {
            pos += dataSize;
            width  = nextWidth;
            height = nextHeight;
            continue;
        }

        const uint32_t expected = LevelByteSize(info.format, width, height);
        if (expected == 0 || expected > kMaxLevelBytes || dataSize < expected)
            return false;

        std::vector<uint8_t> pixels(expected);
        if (!reader.ReadAt(base + pos, pixels.data(), expected))
            return false;

        std::vector<uint8_t> rgba;
        bool ok = false;
        if (info.format == PixelFormat::DXT1 || info.format == PixelFormat::DXT3 || info.format == PixelFormat::DXT5)
            ok = DecodeDxt(pixels.data(), width, height, info.format, rgba);
        else
            ok = DecodeUncompressed(pixels.data(), palette.empty() ? nullptr : palette.data(), width, height,
                                    info.format, rgba);
        if (!ok)
            return false;

        ResizeToThumb(std::move(rgba), width, height, thumbOut);
        return true;
    }
    return false;
}

// Cari tekstur bernama `wantedLower` di TXD [base, base + size) lalu decode ke 128x128.
bool ExtractThumbnail(const FileReader& reader, uint64_t base, uint32_t size, const std::string& wantedLower,
                      std::vector<uint8_t>& thumbOut)
{
    Chunk dictionary;
    if (!ReadChunk(reader, base, size, 0, dictionary) || dictionary.type != kRwIdTextureDictionary)
        return false;

    const uint32_t end = (dictionary.size <= size - 12) ? 12 + dictionary.size : size;
    uint32_t pos = 12;

    Chunk info;
    if (!ReadChunk(reader, base, end, pos, info) || info.type != kRwIdStruct || info.size > end - pos - 12)
        return false;
    pos += 12 + info.size;

    for (int guard = 0; guard < 4096; ++guard)
    {
        Chunk chunk;
        if (!ReadChunk(reader, base, end, pos, chunk) || chunk.size > end - pos - 12)
            return false;
        if (chunk.type == kRwIdExtension)
            return false;

        if (chunk.type == kRwIdTextureNative)
        {
            const uint32_t nativeBegin = pos + 12;
            const uint32_t nativeEnd   = nativeBegin + chunk.size;

            Chunk structChunk;
            if (ReadChunk(reader, base, nativeEnd, nativeBegin, structChunk) && structChunk.type == kRwIdStruct &&
                structChunk.size <= nativeEnd - nativeBegin - 12 && structChunk.size >= kRasterHeader)
            {
                const uint32_t data      = nativeBegin + 12;
                const uint32_t structEnd = data + structChunk.size;

                RasterInfo raster;
                if (ReadRasterInfo(reader, base, data, raster) &&
                    (raster.platform == kPlatformD3D8 || raster.platform == kPlatformD3D9) &&
                    NameMatches(raster.name, wantedLower))
                {
                    return DecodeRaster(reader, base, data, structEnd, raster, thumbOut);
                }
            }
        }

        pos += 12 + chunk.size;
    }
    return false;
}

// ---------- kunci ----------

uint64_t HashLower(std::string_view text, uint64_t hash)
{
    for (const char ch : text)
    {
        hash ^= static_cast<unsigned char>(str::ToLower(ch));
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t ThumbKey(const TextureEntry& entry)
{
    uint64_t hash = kFnvOffset64;
    if (entry.category == TexCategory::ServerDL)
    {
        hash = HashLower("dl:", hash);
        hash = HashLower(entry.source, hash);
        hash = HashLower("/", hash);
    }
    hash = HashLower(entry.txdName, hash);
    hash = HashLower("|", hash);
    hash = HashLower(entry.textureName, hash);
    return hash;
}

std::string LocationKey(const TextureEntry& entry)
{
    if (entry.category == TexCategory::ServerDL)
        return "dl:" + str::Lower(entry.source) + "/" + str::Lower(entry.txdName);
    return str::Lower(entry.txdName);
}

std::string DlServerOf(const std::string& root, const std::string& filePath)
{
    if (root.empty() || filePath.size() <= root.size() + 1)
        return "0.3.DL";
    const std::string relative = filePath.substr(root.size() + 1);
    const size_t slash = relative.find_first_of("\\/");
    if (slash == std::string::npos)
        return "0.3.DL";
    return relative.substr(0, slash);
}

} // namespace

// =====================================================================================
//  Bagian 2: TextureManager
// =====================================================================================
TextureManager& TextureManager::Get()
{
    static TextureManager instance;
    return instance;
}

TextureManager::~TextureManager()
{
    // Jangan pernah menghancurkan std::thread yang joinable (std::terminate).
    if (worker_.joinable())
        worker_.detach();
}

bool TextureManager::Initialize(IDirect3DDevice9* device)
{
    if (initialized_)
        return true;
    if (device == nullptr)
        return false;

    D3DCAPS9 caps{};
    if (FAILED(device->GetDeviceCaps(&caps)))
        return false;
    if (caps.MaxTextureWidth < static_cast<DWORD>(kAtlasSize) || caps.MaxTextureHeight < static_cast<DWORD>(kAtlasSize))
    {
        SATF_LOG("TextureManager: GPU tidak mendukung texture %dx%d, thumbnail dinonaktifkan", kAtlasSize, kAtlasSize);
        return false;
    }

    device_         = device;
    useDefaultPool_ = (caps.Caps2 & D3DCAPS2_DYNAMICTEXTURES) != 0;
    deviceLost_     = false;
    atlases_.fill(nullptr);
    atlasCount_ = 0;
    slots_.assign(kMaxSlots, Slot{});
    lru_.clear();
    freeSlots_.clear();
    keyToSlot_.clear();
    pending_.clear();
    failed_.clear();
    frameRequests_.clear();
    generation_ = TextureDatabase::Get().Generation();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = false;
        queue_.clear();
        completed_.clear();
    }

    try
    {
        workerExited_.store(false, std::memory_order_release);
        worker_ = std::thread(&TextureManager::WorkerMain, this);
    }
    catch (const std::exception& ex)
    {
        workerExited_.store(true, std::memory_order_release);
        SATF_LOG("TextureManager: gagal membuat worker thread: %s", ex.what());
        device_ = nullptr;
        return false;
    }

    DeviceResources::Register(this);
    initialized_ = true;
    SATF_LOG("TextureManager siap (pool %s, maks %d atlas %dx%d)", useDefaultPool_ ? "DEFAULT/dynamic" : "MANAGED",
             kMaxAtlases, kAtlasSize, kAtlasSize);
    return true;
}

void TextureManager::Shutdown(bool processTerminating)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();

    if (worker_.joinable())
    {
        if (!processTerminating)
        {
            // Join di bawah loader lock bisa deadlock: tunggu worker keluar dari loop lalu detach.
            for (int i = 0; i < 200 && !workerExited_.load(std::memory_order_acquire); ++i)
                Sleep(10);
        }
        worker_.detach();
    }

    if (processTerminating)
    {
        // Device mungkin sudah hancur; OS membebaskan semua memori proses.
        initialized_ = false;
        return;
    }

    DeviceResources::Unregister(this);
    ReleaseAtlases();
    slots_.clear();
    lru_.clear();
    freeSlots_.clear();
    keyToSlot_.clear();
    pending_.clear();
    failed_.clear();
    frameRequests_.clear();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.clear();
        completed_.clear();
    }

    if (workerExited_.load(std::memory_order_acquire))
    {
        archives_.clear();
        index_.clear();
        indexGeneration_ = ~0ull;
    }

    device_      = nullptr;
    initialized_ = false;
    SATF_LOG("TextureManager dihentikan");
}

TextureManager::Stats TextureManager::GetStats() const
{
    Stats stats;
    stats.atlases     = atlasCount_;
    stats.usedSlots   = static_cast<int>(keyToSlot_.size());
    stats.failed      = failed_.size();
    stats.defaultPool = useDefaultPool_;
    std::lock_guard<std::mutex> lock(mutex_);
    stats.queued    = queue_.size();
    stats.completed = completed_.size();
    return stats;
}

// ---------- atlas & slot (render thread) ----------

bool TextureManager::CreateAtlas()
{
    if (atlasCount_ >= kMaxAtlases || device_ == nullptr || deviceLost_)
        return false;

    IDirect3DTexture9* texture = nullptr;
    HRESULT hr = E_FAIL;
    if (useDefaultPool_)
    {
        hr = device_->CreateTexture(kAtlasSize, kAtlasSize, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                    &texture, nullptr);
        if (FAILED(hr) && atlasCount_ == 0)
        {
            SATF_LOG("TextureManager: atlas DEFAULT gagal (0x%08lX), beralih ke MANAGED", static_cast<unsigned long>(hr));
            useDefaultPool_ = false;
        }
    }
    if (!useDefaultPool_)
    {
        hr = device_->CreateTexture(kAtlasSize, kAtlasSize, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr);
    }

    if (FAILED(hr) || texture == nullptr)
    {
        SATF_LOG("TextureManager: gagal membuat atlas #%d (0x%08lX)", atlasCount_ + 1, static_cast<unsigned long>(hr));
        return false;
    }

    const int atlasIndex = atlasCount_;
    atlases_[static_cast<size_t>(atlasIndex)] = texture;
    ++atlasCount_;

    // Slot baru dimasukkan terbalik agar diambil berurutan dari kiri atas.
    for (int i = kSlotsPerAtlas - 1; i >= 0; --i)
        freeSlots_.push_back(atlasIndex * kSlotsPerAtlas + i);

    SATF_LOG("TextureManager: atlas #%d dibuat", atlasCount_);
    return true;
}

void TextureManager::ReleaseAtlases()
{
    for (IDirect3DTexture9*& texture : atlases_)
    {
        if (texture != nullptr)
        {
            texture->Release();
            texture = nullptr;
        }
    }
    atlasCount_ = 0;
    ResetSlotMapping();
}

void TextureManager::ResetSlotMapping()
{
    for (Slot& slot : slots_)
    {
        slot.used = false;
        slot.key  = 0;
    }
    lru_.clear();
    keyToSlot_.clear();
    freeSlots_.clear();

    for (int atlas = atlasCount_ - 1; atlas >= 0; --atlas)
    {
        for (int i = kSlotsPerAtlas - 1; i >= 0; --i)
            freeSlots_.push_back(atlas * kSlotsPerAtlas + i);
    }
}

int TextureManager::AllocateSlot(uint64_t key)
{
    int slot = -1;

    if (freeSlots_.empty() && atlasCount_ < kMaxAtlases)
        CreateAtlas();

    if (!freeSlots_.empty())
    {
        slot = freeSlots_.back();
        freeSlots_.pop_back();
    }
    else if (!lru_.empty())
    {
        // Atlas penuh: timpa slot yang paling lama tidak terlihat.
        slot = lru_.back();
        lru_.pop_back();
        keyToSlot_.erase(slots_[static_cast<size_t>(slot)].key);
        slots_[static_cast<size_t>(slot)].used = false;
    }

    if (slot < 0)
        return -1;

    Slot& entry = slots_[static_cast<size_t>(slot)];
    entry.key   = key;
    entry.used  = true;
    lru_.push_front(slot);
    entry.lruIt = lru_.begin();
    keyToSlot_[key] = slot;
    return slot;
}

void TextureManager::FreeSlot(int slot)
{
    Slot& entry = slots_[static_cast<size_t>(slot)];
    if (!entry.used)
        return;
    keyToSlot_.erase(entry.key);
    lru_.erase(entry.lruIt);
    entry.used = false;
    entry.key  = 0;
    freeSlots_.push_back(slot);
}

void TextureManager::Touch(int slot)
{
    Slot& entry = slots_[static_cast<size_t>(slot)];
    if (entry.used && entry.lruIt != lru_.begin())
        lru_.splice(lru_.begin(), lru_, entry.lruIt);
}

bool TextureManager::UploadToSlot(int slot, const uint8_t* rgba)
{
    const int atlas = slot / kSlotsPerAtlas;
    const int index = slot % kSlotsPerAtlas;
    IDirect3DTexture9* texture = atlases_[static_cast<size_t>(atlas)];
    if (texture == nullptr)
        return false;

    RECT rect;
    rect.left   = (index % kSlotsPerRow) * kThumbSize;
    rect.top    = (index / kSlotsPerRow) * kThumbSize;
    rect.right  = rect.left + kThumbSize;
    rect.bottom = rect.top + kThumbSize;

    D3DLOCKED_RECT locked{};
    if (FAILED(texture->LockRect(0, &locked, &rect, 0)))
        return false;

    for (int y = 0; y < kThumbSize; ++y)
    {
        uint8_t*       dst = static_cast<uint8_t*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch;
        const uint8_t* src = rgba + static_cast<size_t>(y) * kThumbSize * 4;
        for (int x = 0; x < kThumbSize; ++x)
        {
            dst[x * 4 + 0] = src[x * 4 + 2]; // B
            dst[x * 4 + 1] = src[x * 4 + 1]; // G
            dst[x * 4 + 2] = src[x * 4 + 0]; // R
            dst[x * 4 + 3] = src[x * 4 + 3]; // A
        }
    }

    texture->UnlockRect(0);
    return true;
}

void TextureManager::FillView(int slot, ThumbnailView& out) const
{
    const int atlas = slot / kSlotsPerAtlas;
    const int index = slot % kSlotsPerAtlas;
    const float px  = static_cast<float>((index % kSlotsPerRow) * kThumbSize);
    const float py  = static_cast<float>((index / kSlotsPerRow) * kThumbSize);
    const float inv = 1.0f / static_cast<float>(kAtlasSize);

    // Inset setengah texel agar filtering bilinear tidak bocor ke slot tetangga.
    out.texture = (ImTextureID)(intptr_t)atlases_[static_cast<size_t>(atlas)];
    out.uv0     = ImVec2((px + 0.5f) * inv, (py + 0.5f) * inv);
    out.uv1     = ImVec2((px + kThumbSize - 0.5f) * inv, (py + kThumbSize - 0.5f) * inv);
}

void TextureManager::HandleGenerationChange(uint64_t generation)
{
    // Database berubah (Re-Scan / modloader / server 0.3.DL baru): mapping dikosongkan,
    // texture D3D9 tetap dipakai ulang.
    generation_ = generation;
    ResetSlotMapping();
    pending_.clear();
    failed_.clear();
    frameRequests_.clear();

    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
}

// ---------- IThumbnailProvider ----------

void TextureManager::BeginFrame()
{
    if (!initialized_)
        return;

    const uint64_t generation = TextureDatabase::Get().Generation();
    if (generation != generation_)
        HandleGenerationChange(generation);

    // 1. Permintaan frame sebelumnya -> depan antrean (urutan kartu dipertahankan).
    if (!frameRequests_.empty())
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto it = frameRequests_.rbegin(); it != frameRequests_.rend(); ++it)
                queue_.push_front(std::move(*it));
            while (queue_.size() > kMaxQueue)
            {
                pending_.erase(queue_.back().key); // dibuang; diminta ulang bila terlihat lagi
                queue_.pop_back();
            }
        }
        frameRequests_.clear();
        cv_.notify_one();
    }

    if (deviceLost_ || device_ == nullptr)
        return;

    // 2. Upload maksimal kUploadsPerFrame thumbnail ke atlas.
    int uploads = 0;
    while (uploads < kUploadsPerFrame)
    {
        Result result;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (completed_.empty())
                break;
            result = std::move(completed_.front());
            completed_.pop_front();
        }
        cv_.notify_one(); // ruang di completed_ bertambah -> worker boleh lanjut

        if (result.generation != generation_)
            continue;

        pending_.erase(result.key);

        if (!result.ok || result.rgba.size() != static_cast<size_t>(kThumbSize) * kThumbSize * 4)
        {
            if (failed_.size() >= kMaxFailedKeys)
                failed_.clear();
            failed_.insert(result.key);
            continue;
        }

        if (keyToSlot_.find(result.key) != keyToSlot_.end())
            continue;

        const int slot = AllocateSlot(result.key);
        if (slot < 0)
            continue;

        if (!UploadToSlot(slot, result.rgba.data()))
        {
            FreeSlot(slot);
            continue;
        }
        ++uploads;
    }
}

ThumbState TextureManager::Acquire(const TextureEntry& entry, ThumbnailView& out)
{
    if (!initialized_)
        return ThumbState::Unavailable;

    const uint64_t key = ThumbKey(entry);

    if (!deviceLost_)
    {
        const auto it = keyToSlot_.find(key);
        if (it != keyToSlot_.end())
        {
            Touch(it->second);
            FillView(it->second, out);
            return ThumbState::Ready;
        }
    }

    if (failed_.find(key) != failed_.end())
        return ThumbState::Unavailable;

    if (pending_.insert(key).second)
    {
        Request request;
        request.key          = key;
        request.generation   = generation_;
        request.locationKey  = LocationKey(entry);
        request.textureLower = str::Lower(entry.textureName);
        frameRequests_.push_back(std::move(request));
    }
    return ThumbState::Pending;
}

// ---------- IDeviceResource ----------

void TextureManager::OnDeviceLost()
{
    deviceLost_ = true;
    if (useDefaultPool_)
    {
        // D3DPOOL_DEFAULT wajib dilepas sebelum Reset. Isi slot hilang -> di-decode ulang nanti.
        ReleaseAtlases();
        SATF_LOG("TextureManager: atlas DEFAULT dilepas (device lost)");
    }
}

void TextureManager::OnDeviceReset(IDirect3DDevice9* device)
{
    if (device != nullptr)
        device_ = device;
    deviceLost_ = false;
    // Atlas DEFAULT dibuat ulang secara lazy di AllocateSlot(). MANAGED tidak perlu apa-apa.
    // Permintaan yang masih pending tetap jalan; hasilnya di-upload ke atlas baru.
}

// ---------- worker thread ----------

void TextureManager::WorkerMain()
{
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

    for (;;)
    {
        Request request;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stop_ || (!queue_.empty() && completed_.size() < kMaxCompleted); });
            if (stop_)
                break;
            request = std::move(queue_.front());
            queue_.pop_front();
        }

        Result result;
        result.key        = request.key;
        result.generation = request.generation;
        try
        {
            result.ok = LoadThumbnail(request, result.rgba);
        }
        catch (const std::exception& ex)
        {
            SATF_LOG("TextureManager: exception saat decode: %s", ex.what());
            result.ok = false;
            result.rgba.clear();
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_)
                break;
            completed_.push_back(std::move(result));
        }
    }

    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
    workerExited_.store(true, std::memory_order_release);
}

void TextureManager::BuildIndex(uint64_t generation)
{
    archives_.clear();
    index_.clear();
    indexGeneration_ = generation;

    GameSources sources;
    std::string error;
    if (!LocateGameSources(paths::GetGameDirectory(), sources, error))
    {
        SATF_LOG("TextureManager: index TXD gagal: %s", error.c_str());
        return;
    }

    for (const std::string& imgPath : sources.imgFiles)
    {
        auto archive = std::make_unique<ImgArchive>();
        if (!archive->Open(imgPath))
            continue;

        const int archiveIndex = static_cast<int>(archives_.size());
        for (const ImgEntry& entry : archive->Entries())
        {
            if (!str::EndsWithI(entry.name, ".txd"))
                continue;
            const std::string key = str::Lower(str::FileStem(entry.name));
            const auto existing = index_.find(key);
            if (existing != index_.end() && existing->second.archive == archiveIndex)
                continue; // di dalam satu arsip, entri pertama yang dipakai

            TxdLocation location;
            location.archive = archiveIndex;
            location.offset  = entry.offset;
            location.size    = entry.size;
            index_[key]      = std::move(location);
        }
        archives_.push_back(std::move(archive));
    }

    for (const std::string& loosePath : sources.looseTxds)
    {
        TxdLocation location;
        location.path = loosePath;
        index_[str::Lower(str::FileStem(loosePath))] = std::move(location);
    }

    for (const std::string& dlPath : sources.dlCacheFiles)
    {
        std::string stem = str::FileStem(dlPath);
        if (stem.empty())
            stem = str::FileName(dlPath);
        TxdLocation location;
        location.path = dlPath;
        index_["dl:" + str::Lower(DlServerOf(sources.dlCacheRoot, dlPath)) + "/" + str::Lower(stem)] = std::move(location);
    }

    SATF_LOG("TextureManager: index TXD %u entri dari %u arsip", static_cast<unsigned>(index_.size()),
             static_cast<unsigned>(archives_.size()));
}

bool TextureManager::LoadThumbnail(const Request& request, std::vector<uint8_t>& rgbaOut)
{
    if (indexGeneration_ != request.generation)
        BuildIndex(request.generation);

    const auto it = index_.find(request.locationKey);
    if (it == index_.end())
        return false;

    const TxdLocation& location = it->second;
    if (location.archive >= 0)
    {
        const ImgArchive& archive = *archives_[static_cast<size_t>(location.archive)];
        return ExtractThumbnail(archive.Reader(), location.offset, location.size, request.textureLower, rgbaOut);
    }

    FileReader reader;
    if (!reader.Open(location.path) || !LooksLikeTxdFile(reader))
        return false;
    return ExtractThumbnail(reader, 0, static_cast<uint32_t>(reader.Size()), request.textureLower, rgbaOut);
}

} // namespace satf
