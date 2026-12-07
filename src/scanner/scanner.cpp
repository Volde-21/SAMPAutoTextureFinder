#include "scanner/scanner.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/StringUtil.h"
#include "data/TextureDatabase.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <charconv>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace satf {

// =====================================================================================
//  Konstanta & helper internal
// =====================================================================================
namespace {

constexpr uint32_t kPlatformXbox = 5;
constexpr uint32_t kPlatformD3D8 = 8;
constexpr uint32_t kPlatformD3D9 = 9;
constexpr uint32_t kPlatformPS2  = 0x00325350; // "PS2\0"

constexpr size_t   kMaxTexturesPerTxd = 4096;
constexpr uint64_t kImgSectorSize     = 2048;
constexpr uint32_t kMaxImgEntries     = 500000;
constexpr uint64_t kMaxTextFileSize   = 16ull * 1024 * 1024;
constexpr uint64_t kMaxTxdFileSize    = 256ull * 1024 * 1024;
constexpr uint64_t kMaxCacheFileSize  = 512ull * 1024 * 1024;
constexpr int      kMaxDirDepth       = 16;

constexpr const char* kCacheFileName = "samp_tex_cache.bin";
constexpr char        kCacheMagic[4] = {'S', 'T', 'F', 'C'};

double NowMs()
{
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

struct ChunkHeader
{
    uint32_t type    = 0;
    uint32_t size    = 0;
    uint32_t version = 0;
};

// Membaca header chunk 12 byte di `pos` bila masih muat di dalam `limit`.
bool ReadChunkHeader(const FileReader& reader, uint64_t base, uint32_t limit, uint32_t pos, ChunkHeader& out)
{
    if (pos > limit || limit - pos < 12)
        return false;
    uint32_t raw[3] = {};
    if (!reader.ReadAt(base + pos, raw, 12))
        return false;
    out.type    = raw[0];
    out.size    = raw[1];
    out.version = raw[2];
    return true;
}

// Nama fixed-length (dipotong di NUL), hanya ASCII cetak. String kosong bila tidak valid.
std::string CleanName(const char* data, size_t maxLength)
{
    size_t length = 0;
    while (length < maxLength && data[length] != '\0')
        ++length;

    const std::string_view view = str::Trim(std::string_view(data, length));
    if (view.empty())
        return std::string();

    for (const char ch : view)
    {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c > 0x7E)
            return std::string();
    }
    return std::string(view);
}

// Texture Native: [Struct][...]. Untuk PC/Xbox nama ada di Struct+8 (32 byte).
// Untuk PS2 Struct hanya berisi platform, nama ada di chunk String berikutnya.
bool ReadTextureNativeName(const FileReader& reader, uint64_t base, uint32_t begin, uint32_t end, std::string& out)
{
    ChunkHeader structHeader;
    if (!ReadChunkHeader(reader, base, end, begin, structHeader) || structHeader.type != kRwIdStruct)
        return false;
    if (structHeader.size < 4 || structHeader.size > end - begin - 12)
        return false;

    const uint32_t data = begin + 12;
    uint32_t platform = 0;
    if (!reader.ReadAt(base + data, &platform, 4))
        return false;

    if (platform == kPlatformD3D8 || platform == kPlatformD3D9 || platform == kPlatformXbox)
    {
        if (structHeader.size < 8 + 32)
            return false;
        char name[32] = {};
        if (!reader.ReadAt(base + data + 8, name, 32))
            return false;
        out = CleanName(name, sizeof(name));
        return !out.empty();
    }

    if (platform == kPlatformPS2)
    {
        const uint32_t pos = data + structHeader.size;
        ChunkHeader stringHeader;
        if (!ReadChunkHeader(reader, base, end, pos, stringHeader) || stringHeader.type != kRwIdString)
            return false;
        if (stringHeader.size == 0 || stringHeader.size > 64 || stringHeader.size > end - pos - 12)
            return false;
        char name[64] = {};
        if (!reader.ReadAt(base + pos + 12, name, stringHeader.size))
            return false;
        out = CleanName(name, stringHeader.size);
        return !out.empty();
    }

    return false;
}

bool ParseInt32(std::string_view text, int32_t& out)
{
    const char* first = text.data();
    const char* last  = text.data() + text.size();
    const auto result = std::from_chars(first, last, out);
    return result.ec == std::errc() && result.ptr == last;
}

struct FileStamp
{
    bool     exists = false;
    uint64_t size   = 0;
    uint64_t mtime  = 0;
};

FileStamp StampFile(const std::string& path)
{
    FileStamp stamp;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &data))
        return stamp;
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return stamp;

    stamp.exists = true;
    stamp.size   = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    stamp.mtime  = (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    return stamp;
}

bool DirectoryExists(const std::string& path)
{
    const DWORD attributes = GetFileAttributesA(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// Enumerasi file. Folder/file berawalan '.' dilewati (konvensi modloader untuk "nonaktif").
void EnumerateFiles(const std::string& directory, bool recursive, int depth, std::vector<std::string>& out)
{
    if (depth > kMaxDirDepth)
        return;

    WIN32_FIND_DATAA findData{};
    const std::string pattern = directory + "\\*";
    HANDLE find = FindFirstFileExA(pattern.c_str(), FindExInfoBasic, &findData, FindExSearchNameMatch, nullptr,
                                   FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE)
        return;

    std::vector<std::string> subdirectories;
    do
    {
        const char* name = findData.cFileName;
        if (name[0] == '.')
            continue;

        std::string fullPath = directory + "\\" + name;
        if ((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            if (recursive && (findData.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
                subdirectories.push_back(std::move(fullPath));
        }
        else
        {
            out.push_back(std::move(fullPath));
        }
    } while (FindNextFileA(find, &findData));

    FindClose(find);

    std::sort(subdirectories.begin(), subdirectories.end());
    for (const std::string& subdirectory : subdirectories)
        EnumerateFiles(subdirectory, recursive, depth + 1, out);
}

std::string LocalAppDataCacheDirectory()
{
    char buffer[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathA(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, buffer)))
        return std::string();
    return paths::Join(buffer, "SAMPTextureFinder");
}

// Folder pertama di bawah root cache 0.3.DL = folder server (mis. "127.0.0.1.7777").
std::string DlServerTag(const std::string& root, const std::string& filePath)
{
    if (root.empty() || filePath.size() <= root.size() + 1)
        return "0.3.DL";
    std::string relative = filePath.substr(root.size() + 1);
    const size_t slash = relative.find_first_of("\\/");
    if (slash == std::string::npos)
        return "0.3.DL";
    return relative.substr(0, slash);
}

void SetProgress(float progress, const char* fmt, ...)
{
    char message[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);
    TextureDatabase::Get().SetStatus(DbState::Scanning, progress, message);
}

} // namespace

// =====================================================================================
//  IMG
// =====================================================================================
bool ImgArchive::Open(const std::string& path)
{
    entries_.clear();
    path_ = path;

    if (!reader_.Open(path))
    {
        SATF_LOG("IMG: gagal membuka %s", path.c_str());
        return false;
    }

    char header[8] = {};
    if (!reader_.ReadAt(0, header, sizeof(header)))
        return false;
    if (std::memcmp(header, "VER2", 4) != 0)
    {
        SATF_LOG("IMG: %s bukan format VER2 (GTA SA), dilewati", path.c_str());
        return false;
    }

    uint32_t count = 0;
    std::memcpy(&count, header + 4, sizeof(count));
    if (count == 0)
        return true;
    if (count > kMaxImgEntries)
    {
        SATF_LOG("IMG: %s jumlah entri tidak wajar (%u)", path.c_str(), count);
        return false;
    }

    std::vector<uint8_t> directory(static_cast<size_t>(count) * 32);
    if (!reader_.ReadAt(8, directory.data(), static_cast<uint32_t>(directory.size())))
    {
        SATF_LOG("IMG: %s direktori terpotong", path.c_str());
        return false;
    }

    const uint64_t fileSize = reader_.Size();
    entries_.reserve(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint8_t* raw = directory.data() + static_cast<size_t>(i) * 32;

        uint32_t offsetSectors = 0;
        uint16_t streamingSize = 0;
        uint16_t archiveSize   = 0;
        std::memcpy(&offsetSectors, raw + 0, 4);
        std::memcpy(&streamingSize, raw + 4, 2);
        std::memcpy(&archiveSize, raw + 6, 2);

        std::string name = CleanName(reinterpret_cast<const char*>(raw + 8), 24);
        const uint32_t sectors = streamingSize != 0 ? streamingSize : archiveSize;
        if (name.empty() || sectors == 0)
            continue;

        const uint64_t offset = static_cast<uint64_t>(offsetSectors) * kImgSectorSize;
        if (offset >= fileSize)
            continue;
        uint64_t size = static_cast<uint64_t>(sectors) * kImgSectorSize;
        if (size > fileSize - offset)
            size = fileSize - offset;

        entries_.push_back(ImgEntry{std::move(name), offset, static_cast<uint32_t>(size)});
    }
    return true;
}

// =====================================================================================
//  TXD
// =====================================================================================
bool ParseTxdTextureNames(const FileReader& reader, uint64_t base, uint32_t size, std::vector<std::string>& outNames)
{
    outNames.clear();

    ChunkHeader dictionary;
    if (!ReadChunkHeader(reader, base, size, 0, dictionary) || dictionary.type != kRwIdTextureDictionary)
        return false;

    const uint32_t end = (dictionary.size <= size - 12) ? 12 + dictionary.size : size;
    uint32_t pos = 12;

    // Struct TXD: uint16 jumlah tekstur + uint16 device id.
    ChunkHeader info;
    if (!ReadChunkHeader(reader, base, end, pos, info) || info.type != kRwIdStruct)
        return false;
    if (info.size < 2 || info.size > end - pos - 12)
        return false;

    uint16_t declaredCount = 0;
    if (!reader.ReadAt(base + pos + 12, &declaredCount, sizeof(declaredCount)))
        return false;
    pos += 12 + info.size;

    const size_t expected = std::min<size_t>(declaredCount, kMaxTexturesPerTxd);
    outNames.reserve(expected);

    while (outNames.size() < expected)
    {
        ChunkHeader chunk;
        if (!ReadChunkHeader(reader, base, end, pos, chunk))
            break;
        if (chunk.size > end - pos - 12)
            break;

        if (chunk.type == kRwIdTextureNative)
        {
            std::string name;
            if (ReadTextureNativeName(reader, base, pos + 12, pos + 12 + chunk.size, name))
                outNames.push_back(std::move(name));
        }
        else if (chunk.type == kRwIdExtension)
        {
            break; // extension TXD = akhir daftar tekstur
        }

        pos += 12 + chunk.size; // lompati data piksel tanpa membacanya
    }
    return true;
}

bool LooksLikeTxdFile(const FileReader& reader)
{
    if (!reader.IsOpen() || reader.Size() < 24 || reader.Size() > kMaxTxdFileSize)
        return false;

    uint32_t header[3] = {};
    if (!reader.ReadAt(0, header, sizeof(header)))
        return false;
    return header[0] == kRwIdTextureDictionary && header[1] >= 12 && header[1] <= reader.Size() - 12;
}

// =====================================================================================
//  IDE / DAT
// =====================================================================================
bool ParseIdeFile(const std::string& path, std::vector<IdeModel>& out)
{
    FileReader reader;
    if (!reader.Open(path))
        return false;
    std::vector<uint8_t> buffer;
    if (!reader.ReadAll(buffer, kMaxTextFileSize))
        return false;

    enum class Section
    {
        None,
        Objects,
        Ignored
    };
    Section section = Section::None;

    const std::string_view text(reinterpret_cast<const char*>(buffer.data()), buffer.size());
    str::ForEachLine(text, [&](std::string_view line) {
        const std::vector<std::string_view> fields = str::SplitFields(line);
        if (fields.empty())
            return;

        if (fields.size() == 1)
        {
            const std::string_view keyword = fields[0];
            if (str::EqualsI(keyword, "end"))
                section = Section::None;
            else if (str::EqualsI(keyword, "objs") || str::EqualsI(keyword, "tobj") || str::EqualsI(keyword, "anim"))
                section = Section::Objects;
            else
                section = Section::Ignored; // weap, cars, peds, hier, txdp, 2dfx, path, ...
            return;
        }

        if (section != Section::Objects || fields.size() < 3)
            return;

        int32_t id = 0;
        if (!ParseInt32(fields[0], id) || id <= 0 || id > 65535)
            return;

        IdeModel model;
        model.id        = id;
        model.modelName = std::string(fields[1]);
        model.txdName   = std::string(fields[2]);
        out.push_back(std::move(model));
    });
    return true;
}

bool ParseDatFile(const std::string& path, std::vector<std::string>& idePaths, std::vector<std::string>& imgPaths)
{
    FileReader reader;
    if (!reader.Open(path))
        return false;
    std::vector<uint8_t> buffer;
    if (!reader.ReadAll(buffer, kMaxTextFileSize))
        return false;

    const std::string_view text(reinterpret_cast<const char*>(buffer.data()), buffer.size());
    str::ForEachLine(text, [&](std::string_view line) {
        size_t split = 0;
        while (split < line.size() && !str::IsSpace(line[split]))
            ++split;
        const std::string_view keyword = line.substr(0, split);
        const std::string_view value   = str::Trim(line.substr(split));
        if (value.empty())
            return;

        if (str::EqualsI(keyword, "IDE"))
            idePaths.emplace_back(value);
        else if (str::EqualsI(keyword, "IMG"))
            imgPaths.emplace_back(value);
    });
    return true;
}

// =====================================================================================
//  Penemuan sumber data
// =====================================================================================
std::string GetSampDlCacheDirectory()
{
    char documents[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents)))
        return std::string();
    return paths::Join(paths::Join(paths::Join(documents, "GTA San Andreas User Files"), "SAMP"), "cache");
}

bool LocateGameSources(const std::string& gameDir, GameSources& out, std::string& error)
{
    out = GameSources();

    // --- modloader: file .ide/.dat menimpa file stock dengan nama yang sama ---
    std::vector<std::string> modFiles;
    const std::string modloaderDir = paths::Join(gameDir, "modloader");
    if (DirectoryExists(modloaderDir))
        EnumerateFiles(modloaderDir, true, 0, modFiles);
    std::sort(modFiles.begin(), modFiles.end());

    std::unordered_map<std::string, std::string> modOverrides; // nama file lower -> path
    std::vector<std::string> modIdes;
    std::vector<std::string> modImgs;
    for (const std::string& file : modFiles)
    {
        const std::string name = str::Lower(str::FileName(file));
        if (str::EndsWithI(name, ".ide"))
        {
            modOverrides[name] = file;
            modIdes.push_back(file);
        }
        else if (str::EndsWithI(name, ".dat"))
        {
            modOverrides[name] = file;
        }
        else if (str::EndsWithI(name, ".img"))
        {
            modImgs.push_back(file);
        }
        else if (str::EndsWithI(name, ".txd"))
        {
            out.looseTxds.push_back(file);
        }
    }

    auto resolve = [&](const std::string& relative) {
        const std::string normalized = str::NormalizeSlashes(relative);
        const auto it = modOverrides.find(str::Lower(str::FileName(normalized)));
        if (it != modOverrides.end())
            return it->second;
        if (str::IsAbsolutePath(normalized))
            return normalized;
        return paths::Join(gameDir, normalized);
    };

    std::unordered_set<std::string> seen;
    auto addUnique = [&](std::vector<std::string>& list, const std::string& path) {
        if (!StampFile(path).exists)
            return;
        if (seen.insert(str::Lower(path)).second)
            list.push_back(path);
    };

    // --- default.dat + gta.dat ---
    std::vector<std::string> ideRelative;
    std::vector<std::string> imgRelative;
    for (const char* datName : {"data\\default.dat", "data\\gta.dat"})
    {
        const std::string datPath = resolve(datName);
        if (ParseDatFile(datPath, ideRelative, imgRelative))
            out.datFiles.push_back(datPath);
    }
    if (out.datFiles.empty())
    {
        error = "data\\gta.dat tidak ditemukan";
        return false;
    }

    for (const std::string& relative : ideRelative)
        addUnique(out.ideFiles, resolve(relative));

    // --- folder SAMP (samp.ide / samp.img, model objek SA-MP 18631+) ---
    std::vector<std::string> sampFiles;
    const std::string sampDir = paths::Join(gameDir, "SAMP");
    if (DirectoryExists(sampDir))
        EnumerateFiles(sampDir, false, 0, sampFiles);
    std::sort(sampFiles.begin(), sampFiles.end());

    std::vector<std::string> sampImgs;
    for (const std::string& file : sampFiles)
    {
        if (str::EndsWithI(file, ".ide"))
            addUnique(out.ideFiles, file);
        else if (str::EndsWithI(file, ".img"))
            sampImgs.push_back(file);
    }

    // --- IDE baru dari modloader (yang tidak menimpa file stock) ---
    for (const std::string& file : modIdes)
        addUnique(out.ideFiles, file);

    // --- IMG: urutan = prioritas rendah -> tinggi ---
    addUnique(out.imgFiles, paths::Join(gameDir, "models\\gta3.img"));
    if (out.imgFiles.empty())
    {
        error = "models\\gta3.img tidak ditemukan";
        return false;
    }
    addUnique(out.imgFiles, paths::Join(gameDir, "models\\gta_int.img"));
    for (const std::string& relative : imgRelative)
        addUnique(out.imgFiles, resolve(relative));
    for (const std::string& file : sampImgs)
        addUnique(out.imgFiles, file);
    for (const std::string& file : modImgs)
        addUnique(out.imgFiles, file);

    // --- cache 0.3.DL ---
    out.dlCacheRoot = GetSampDlCacheDirectory();
    if (!out.dlCacheRoot.empty() && DirectoryExists(out.dlCacheRoot))
    {
        EnumerateFiles(out.dlCacheRoot, true, 0, out.dlCacheFiles);
        std::sort(out.dlCacheFiles.begin(), out.dlCacheFiles.end());
    }

    // --- fingerprint: path + ukuran + waktu modifikasi semua sumber ---
    uint64_t hash = Fnv1a64("SATF-sources");
    const uint32_t formatVersion = cache::kFormatVersion;
    hash = Fnv1a64(std::string_view(reinterpret_cast<const char*>(&formatVersion), sizeof(formatVersion)), hash);

    auto mix = [&](const std::vector<std::string>& files) {
        for (const std::string& file : files)
        {
            const FileStamp stamp = StampFile(file);
            hash = Fnv1a64(str::Lower(file), hash);
            hash = Fnv1a64(std::string_view(reinterpret_cast<const char*>(&stamp.size), sizeof(stamp.size)), hash);
            hash = Fnv1a64(std::string_view(reinterpret_cast<const char*>(&stamp.mtime), sizeof(stamp.mtime)), hash);
        }
    };
    mix(out.datFiles);
    mix(out.ideFiles);
    mix(out.imgFiles);
    mix(out.looseTxds);
    mix(out.dlCacheFiles);
    out.fingerprint = hash;

    SATF_LOG("Sumber: %u DAT, %u IDE, %u IMG, %u TXD modloader, %u file cache 0.3.DL",
             static_cast<unsigned>(out.datFiles.size()), static_cast<unsigned>(out.ideFiles.size()),
             static_cast<unsigned>(out.imgFiles.size()), static_cast<unsigned>(out.looseTxds.size()),
             static_cast<unsigned>(out.dlCacheFiles.size()));
    return true;
}

// =====================================================================================
//  Binary cache
//
//  [CacheHeader]
//  [string table]  stringCount x (uint8 length, bytes)
//  [entries]       entryCount  x (int32 modelId, uint32 txd, uint32 tex, uint32 source, uint8 category)
//  payloadHash = FNV-1a 64 atas seluruh string table + entries.
// =====================================================================================
namespace cache {

namespace {

#pragma pack(push, 1)
struct CacheHeader
{
    char     magic[4];
    uint32_t formatVersion;
    uint64_t fingerprint;
    uint32_t stringCount;
    uint32_t entryCount;
    uint32_t payloadSize;
    uint64_t payloadHash;
};
#pragma pack(pop)

constexpr size_t kEntryRecordSize = 4 + 4 + 4 + 4 + 1;

template <typename T>
void Append(std::vector<uint8_t>& buffer, const T& value)
{
    const size_t offset = buffer.size();
    buffer.resize(offset + sizeof(T));
    std::memcpy(buffer.data() + offset, &value, sizeof(T));
}

template <typename T>
bool Take(const uint8_t*& cursor, const uint8_t* end, T& out)
{
    if (static_cast<size_t>(end - cursor) < sizeof(T))
        return false;
    std::memcpy(&out, cursor, sizeof(T));
    cursor += sizeof(T);
    return true;
}

bool WriteWholeFile(const std::string& path, const void* data1, size_t size1, const void* data2, size_t size2)
{
    HANDLE file = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    bool ok = true;
    DWORD written = 0;
    if (!WriteFile(file, data1, static_cast<DWORD>(size1), &written, nullptr) || written != size1)
        ok = false;
    if (ok && size2 > 0 && (!WriteFile(file, data2, static_cast<DWORD>(size2), &written, nullptr) || written != size2))
        ok = false;
    if (ok && !FlushFileBuffers(file))
        ok = false;

    CloseHandle(file);
    if (!ok)
        DeleteFileA(path.c_str());
    return ok;
}

} // namespace

bool Save(const std::string& path, uint64_t fingerprint, const std::vector<TextureEntry>& entries)
{
    std::vector<uint8_t>                      strings;
    std::unordered_map<std::string, uint32_t> stringIndex;
    stringIndex.reserve(entries.size() / 2 + 16);

    auto intern = [&](const std::string& text) -> uint32_t {
        const auto it = stringIndex.find(text);
        if (it != stringIndex.end())
            return it->second;

        const uint32_t index = static_cast<uint32_t>(stringIndex.size());
        const size_t length = std::min<size_t>(text.size(), 255);
        strings.push_back(static_cast<uint8_t>(length));
        strings.insert(strings.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(length));
        stringIndex.emplace(text, index);
        return index;
    };

    std::vector<uint8_t> records;
    records.reserve(entries.size() * kEntryRecordSize);
    for (const TextureEntry& entry : entries)
    {
        Append(records, entry.modelId);
        Append(records, intern(entry.txdName));
        Append(records, intern(entry.textureName));
        Append(records, intern(entry.source));
        Append(records, static_cast<uint8_t>(entry.category));
    }

    std::vector<uint8_t> payload;
    payload.reserve(strings.size() + records.size());
    payload.insert(payload.end(), strings.begin(), strings.end());
    payload.insert(payload.end(), records.begin(), records.end());

    CacheHeader header{};
    std::memcpy(header.magic, kCacheMagic, sizeof(header.magic));
    header.formatVersion = kFormatVersion;
    header.fingerprint   = fingerprint;
    header.stringCount   = static_cast<uint32_t>(stringIndex.size());
    header.entryCount    = static_cast<uint32_t>(entries.size());
    header.payloadSize   = static_cast<uint32_t>(payload.size());
    header.payloadHash   = Fnv1a64(std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));

    // Tulis ke .tmp lalu rename atomik: cache tidak pernah setengah jadi walau game ditutup paksa.
    const std::string tempPath = path + ".tmp";
    if (!WriteWholeFile(tempPath, &header, sizeof(header), payload.data(), payload.size()))
        return false;
    if (!MoveFileExA(tempPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileA(tempPath.c_str());
        return false;
    }
    return true;
}

LoadResult Load(const std::string& path, uint64_t fingerprint, std::vector<TextureEntry>& out)
{
    out.clear();

    FileReader reader;
    if (!reader.Open(path))
        return LoadResult::Missing;

    CacheHeader header{};
    if (reader.Size() < sizeof(header) || reader.Size() > kMaxCacheFileSize)
        return LoadResult::Corrupt;
    if (!reader.ReadAt(0, &header, sizeof(header)))
        return LoadResult::Corrupt;
    if (std::memcmp(header.magic, kCacheMagic, sizeof(header.magic)) != 0)
        return LoadResult::Corrupt;
    if (header.formatVersion != kFormatVersion || header.fingerprint != fingerprint)
        return LoadResult::Stale;
    if (reader.Size() != sizeof(header) + static_cast<uint64_t>(header.payloadSize))
        return LoadResult::Corrupt;

    std::vector<uint8_t> payload(header.payloadSize);
    if (header.payloadSize > 0 && !reader.ReadAt(sizeof(header), payload.data(), header.payloadSize))
        return LoadResult::Corrupt;
    reader.Close();

    if (Fnv1a64(std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size())) != header.payloadHash)
        return LoadResult::Corrupt;

    const uint8_t* cursor = payload.data();
    const uint8_t* end    = payload.data() + payload.size();

    std::vector<std::string> strings;
    strings.reserve(header.stringCount);
    for (uint32_t i = 0; i < header.stringCount; ++i)
    {
        uint8_t length = 0;
        if (!Take(cursor, end, length) || static_cast<size_t>(end - cursor) < length)
            return LoadResult::Corrupt;
        strings.emplace_back(reinterpret_cast<const char*>(cursor), length);
        cursor += length;
    }

    if (static_cast<size_t>(end - cursor) != static_cast<size_t>(header.entryCount) * kEntryRecordSize)
        return LoadResult::Corrupt;

    out.reserve(header.entryCount);
    for (uint32_t i = 0; i < header.entryCount; ++i)
    {
        int32_t  modelId = 0;
        uint32_t txd = 0, tex = 0, source = 0;
        uint8_t  category = 0;
        if (!Take(cursor, end, modelId) || !Take(cursor, end, txd) || !Take(cursor, end, tex) ||
            !Take(cursor, end, source) || !Take(cursor, end, category))
        {
            out.clear();
            return LoadResult::Corrupt;
        }
        if (txd >= strings.size() || tex >= strings.size() || source >= strings.size())
        {
            out.clear();
            return LoadResult::Corrupt;
        }

        const TexCategory cat = category < static_cast<uint8_t>(TexCategory::Count)
                                    ? static_cast<TexCategory>(category)
                                    : TexCategory::Other;
        out.push_back(MakeTextureEntry(modelId, strings[txd], strings[tex], cat, strings[source]));
    }
    return LoadResult::Ok;
}

} // namespace cache

// =====================================================================================
//  TextureScanner
// =====================================================================================
TextureScanner& TextureScanner::Get()
{
    static TextureScanner instance;
    return instance;
}

TextureScanner::~TextureScanner()
{
    // std::thread yang masih joinable saat dihancurkan memanggil std::terminate.
    // Saat proses berakhir thread sudah dimatikan OS, jadi detach aman.
    if (thread_.joinable())
        thread_.detach();
}

void TextureScanner::Start(const std::string& gameDir)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        gameDir_ = gameDir;
    }
    Launch(false);
}

void TextureScanner::Rescan()
{
    Launch(true);
}

void TextureScanner::Launch(bool forceRescan)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_.load(std::memory_order_acquire))
        return;
    if (gameDir_.empty())
        return;

    if (thread_.joinable())
        thread_.join(); // thread sebelumnya sudah selesai (running_ == false)

    cancel_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    try
    {
        thread_ = std::thread(&TextureScanner::ThreadMain, this, gameDir_, forceRescan);
    }
    catch (const std::exception& ex)
    {
        running_.store(false, std::memory_order_release);
        SATF_LOG("Scanner: gagal membuat thread: %s", ex.what());
        TextureDatabase::Get().SetStatus(DbState::Failed, 0.0f, "Gagal membuat thread scanner");
    }
}

void TextureScanner::Shutdown(bool processTerminating)
{
    cancel_.store(true, std::memory_order_release);

    std::lock_guard<std::mutex> lock(mutex_);
    if (!thread_.joinable())
        return;

    if (!processTerminating)
    {
        // Join di bawah loader lock (DllMain) bisa deadlock, jadi tunggu thread selesai
        // bekerja (maks 3 detik) lalu detach.
        for (int i = 0; i < 300 && running_.load(std::memory_order_acquire); ++i)
            Sleep(10);
    }
    thread_.detach();
}

std::vector<std::string> TextureScanner::CachePaths(const std::string& gameDir) const
{
    std::vector<std::string> result;
    result.push_back(paths::Join(gameDir, kCacheFileName));
    const std::string fallbackDir = LocalAppDataCacheDirectory();
    if (!fallbackDir.empty())
        result.push_back(paths::Join(fallbackDir, kCacheFileName));
    return result;
}

void TextureScanner::ThreadMain(std::string gameDir, bool forceRescan)
{
    struct RunningGuard
    {
        std::atomic<bool>& flag;
        ~RunningGuard() { flag.store(false, std::memory_order_release); }
    } guard{running_};

    // Prioritas CPU + I/O rendah: streaming GTA SA selalu didahulukan, FPS tidak turun.
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);

    TextureDatabase& db = TextureDatabase::Get();
    const double startMs = NowMs();

    try
    {
        SetProgress(0.0f, "Mencari file game...");

        GameSources sources;
        std::string error;
        if (!LocateGameSources(gameDir, sources, error))
        {
            SATF_LOG("Scanner: %s", error.c_str());
            db.SetStatus(DbState::Failed, 0.0f, error);
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
            return;
        }

        const std::vector<std::string> cachePaths = CachePaths(gameDir);

        if (forceRescan)
        {
            for (const std::string& path : cachePaths)
            {
                if (DeleteFileA(path.c_str()))
                    SATF_LOG("Scanner: cache lama dihapus: %s", path.c_str());
            }
        }
        else
        {
            for (const std::string& path : cachePaths)
            {
                const double loadStart = NowMs();
                std::vector<TextureEntry> entries;
                const cache::LoadResult result = cache::Load(path, sources.fingerprint, entries);
                if (result == cache::LoadResult::Ok)
                {
                    const double loadMs = NowMs() - loadStart;
                    const size_t count = entries.size();
                    db.Publish(std::move(entries), false);

                    char message[160];
                    std::snprintf(message, sizeof(message), "%u tekstur (dari cache, %.0f ms)",
                                  static_cast<unsigned>(count), loadMs);
                    db.SetStatus(DbState::Ready, 1.0f, message);
                    SATF_LOG("Scanner: cache dimuat dari %s dalam %.1f ms (%u entri)", path.c_str(), loadMs,
                             static_cast<unsigned>(count));
                    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
                    return;
                }
                if (result == cache::LoadResult::Stale)
                    SATF_LOG("Scanner: cache %s kedaluwarsa (file game/modloader/0.3.DL berubah)", path.c_str());
                else if (result == cache::LoadResult::Corrupt)
                    SATF_LOG("Scanner: cache %s rusak, akan dibuat ulang", path.c_str());
            }
        }

        std::vector<TextureEntry> entries;
        if (!RunFullScan(sources, entries))
        {
            if (IsCancelled())
            {
                SATF_LOG("Scanner: dibatalkan");
                db.SetStatus(DbState::Failed, 0.0f, "Scan dibatalkan");
            }
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
            return;
        }

        if (!ScanDlCache(sources, entries))
        {
            SATF_LOG("Scanner: dibatalkan saat scan cache 0.3.DL");
            db.SetStatus(DbState::Failed, 0.0f, "Scan dibatalkan");
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
            return;
        }

        SetProgress(0.98f, "Menyimpan %s...", kCacheFileName);
        bool saved = false;
        for (const std::string& path : cachePaths)
        {
            const std::string directory = path.substr(0, path.find_last_of('\\'));
            CreateDirectoryA(directory.c_str(), nullptr);
            if (cache::Save(path, sources.fingerprint, entries))
            {
                SATF_LOG("Scanner: cache disimpan ke %s", path.c_str());
                saved = true;
                break;
            }
            SATF_LOG("Scanner: gagal menulis cache ke %s (error %lu)", path.c_str(), GetLastError());
        }

        const double totalSeconds = (NowMs() - startMs) / 1000.0;
        const size_t count = entries.size();
        db.Publish(std::move(entries), false);

        char message[160];
        std::snprintf(message, sizeof(message), "%u tekstur (scan %.1f dtk%s)", static_cast<unsigned>(count),
                      totalSeconds, saved ? "" : ", cache gagal disimpan");
        db.SetStatus(DbState::Ready, 1.0f, message);
        SATF_LOG("Scanner: selesai, %u entri dalam %.2f detik", static_cast<unsigned>(count), totalSeconds);
    }
    catch (const std::exception& ex)
    {
        SATF_LOG("Scanner: exception: %s", ex.what());
        db.SetStatus(DbState::Failed, 0.0f, std::string("Scanner error: ") + ex.what());
    }

    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
}

bool TextureScanner::RunFullScan(const GameSources& sources, std::vector<TextureEntry>& entries)
{
    // ---------- 1. IDE: Model ID -> TXD ----------
    std::vector<IdeModel> models;
    for (size_t i = 0; i < sources.ideFiles.size(); ++i)
    {
        if (IsCancelled())
            return false;
        if (!ParseIdeFile(sources.ideFiles[i], models))
            SATF_LOG("Scanner: gagal membaca IDE %s", sources.ideFiles[i].c_str());
        SetProgress(0.05f * static_cast<float>(i + 1) / static_cast<float>(sources.ideFiles.size()),
                    "Membaca IDE %u/%u...", static_cast<unsigned>(i + 1), static_cast<unsigned>(sources.ideFiles.size()));
    }

    // ID yang sama di file berikutnya menimpa yang lama (perilaku sama seperti game).
    std::map<int32_t, IdeModel> modelsById;
    for (IdeModel& model : models)
        modelsById[model.id] = std::move(model);
    models.clear();
    models.shrink_to_fit();

    std::unordered_set<std::string> neededTxds;
    for (const auto& item : modelsById)
        neededTxds.insert(str::Lower(item.second.txdName));

    SATF_LOG("Scanner: %u model objek, %u TXD unik", static_cast<unsigned>(modelsById.size()),
             static_cast<unsigned>(neededTxds.size()));

    // ---------- 2. Lokasi setiap TXD (IMG / file lepas modloader) ----------
    struct TxdLocation
    {
        int         archive = -1; // index ke `archives`, -1 = file lepas
        uint64_t    offset  = 0;
        uint32_t    size    = 0;
        std::string loosePath;
    };

    std::vector<std::unique_ptr<ImgArchive>>     archives;
    std::unordered_map<std::string, TxdLocation> locations;
    locations.reserve(neededTxds.size());

    for (const std::string& imgPath : sources.imgFiles)
    {
        if (IsCancelled())
            return false;

        auto archive = std::make_unique<ImgArchive>();
        if (!archive->Open(imgPath))
            continue;

        const int archiveIndex = static_cast<int>(archives.size());
        size_t txdCount = 0;
        for (const ImgEntry& entry : archive->Entries())
        {
            if (!str::EndsWithI(entry.name, ".txd"))
                continue;
            const std::string key = str::Lower(str::FileStem(entry.name));
            if (neededTxds.find(key) == neededTxds.end())
                continue;

            // Di dalam satu arsip entri pertama yang dipakai; arsip berikutnya menimpa.
            const auto existing = locations.find(key);
            if (existing != locations.end() && existing->second.archive == archiveIndex)
                continue;

            TxdLocation location;
            location.archive = archiveIndex;
            location.offset  = entry.offset;
            location.size    = entry.size;
            locations[key]   = std::move(location);
            ++txdCount;
        }

        SATF_LOG("Scanner: %s -> %u TXD dipakai", imgPath.c_str(), static_cast<unsigned>(txdCount));
        archives.push_back(std::move(archive));
    }

    for (const std::string& loosePath : sources.looseTxds)
    {
        const std::string key = str::Lower(str::FileStem(loosePath));
        if (neededTxds.find(key) == neededTxds.end())
            continue;
        TxdLocation location;
        location.loosePath = loosePath;
        locations[key]     = std::move(location);
    }

    // Urutkan per arsip lalu offset -> baca disk berurutan (cepat di HDD).
    std::vector<std::pair<const std::string*, const TxdLocation*>> order;
    order.reserve(locations.size());
    for (const auto& item : locations)
        order.emplace_back(&item.first, &item.second);
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
        if (a.second->archive != b.second->archive)
            return a.second->archive < b.second->archive;
        return a.second->offset < b.second->offset;
    });

    // ---------- 3. Nama tekstur tiap TXD ----------
    std::unordered_map<std::string, std::vector<std::string>> txdTextures;
    txdTextures.reserve(order.size());

    size_t failed = 0;
    FileReader looseReader;
    for (size_t i = 0; i < order.size(); ++i)
    {
        if (IsCancelled())
            return false;

        const std::string& key      = *order[i].first;
        const TxdLocation& location = *order[i].second;
        std::vector<std::string> names;
        bool ok = false;

        if (location.archive >= 0)
        {
            const ImgArchive& archive = *archives[static_cast<size_t>(location.archive)];
            ok = ParseTxdTextureNames(archive.Reader(), location.offset, location.size, names);
        }
        else if (looseReader.Open(location.loosePath) && looseReader.Size() <= kMaxTxdFileSize)
        {
            ok = ParseTxdTextureNames(looseReader, 0, static_cast<uint32_t>(looseReader.Size()), names);
            looseReader.Close();
        }

        if (ok && !names.empty())
            txdTextures.emplace(key, std::move(names));
        else
            ++failed;

        if ((i & 31) == 0 || i + 1 == order.size())
        {
            SetProgress(0.05f + 0.80f * static_cast<float>(i + 1) / static_cast<float>(order.size()),
                        "Membaca TXD %u/%u...", static_cast<unsigned>(i + 1), static_cast<unsigned>(order.size()));
        }
    }
    looseReader.Close();
    archives.clear();

    SATF_LOG("Scanner: %u TXD terbaca, %u gagal/kosong, %u TXD tidak ditemukan di IMG",
             static_cast<unsigned>(txdTextures.size()), static_cast<unsigned>(failed),
             static_cast<unsigned>(neededTxds.size() - locations.size()));

    // ---------- 4. Entri (Model ID, TXD, Texture) ----------
    size_t total = 0;
    for (const auto& item : modelsById)
    {
        const auto it = txdTextures.find(str::Lower(item.second.txdName));
        if (it != txdTextures.end())
            total += it->second.size();
    }
    entries.reserve(total + 1024);

    for (const auto& item : modelsById)
    {
        if (IsCancelled())
            return false;
        const IdeModel& model = item.second;
        const auto it = txdTextures.find(str::Lower(model.txdName));
        if (it == txdTextures.end())
            continue;
        for (const std::string& textureName : it->second)
            entries.push_back(MakeTextureEntry(model.id, model.txdName, textureName));
    }
    return true;
}

bool TextureScanner::ScanDlCache(const GameSources& sources, std::vector<TextureEntry>& entries)
{
    if (sources.dlCacheFiles.empty())
        return true;

    size_t txdFiles = 0;
    size_t textures = 0;
    FileReader reader;
    std::vector<std::string> names;

    for (size_t i = 0; i < sources.dlCacheFiles.size(); ++i)
    {
        if (IsCancelled())
            return false;

        const std::string& path = sources.dlCacheFiles[i];

        // Nama file cache 0.3.DL sering berupa hash tanpa ekstensi: deteksi dari header, bukan nama.
        if (reader.Open(path) && LooksLikeTxdFile(reader) &&
            ParseTxdTextureNames(reader, 0, static_cast<uint32_t>(reader.Size()), names) && !names.empty())
        {
            std::string txdName = str::FileStem(path);
            if (txdName.empty())
                txdName = str::FileName(path);
            const std::string server = DlServerTag(sources.dlCacheRoot, path);

            for (const std::string& textureName : names)
            {
                // Model ID custom 0.3.DL belum bisa dipetakan dari file cache: kUnknownModelId (-1).
                entries.push_back(MakeTextureEntry(kUnknownModelId, txdName, textureName, TexCategory::ServerDL, server));
            }
            ++txdFiles;
            textures += names.size();
        }
        reader.Close();

        if ((i & 31) == 0 || i + 1 == sources.dlCacheFiles.size())
        {
            SetProgress(0.85f + 0.13f * static_cast<float>(i + 1) / static_cast<float>(sources.dlCacheFiles.size()),
                        "Membaca cache 0.3.DL %u/%u...", static_cast<unsigned>(i + 1),
                        static_cast<unsigned>(sources.dlCacheFiles.size()));
        }
    }

    SATF_LOG("Scanner: cache 0.3.DL -> %u file TXD, %u tekstur", static_cast<unsigned>(txdFiles),
             static_cast<unsigned>(textures));
    return true;
}

} // namespace satf
