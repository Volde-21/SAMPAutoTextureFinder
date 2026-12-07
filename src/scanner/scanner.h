#pragma once
#include "data/TextureTypes.h"
#include "scanner/FileReader.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// =====================================================================================
//  SA-MP Auto Texture Finder - TAHAP 2: Auto-Scanner & Binary Indexer
//
//  Sumber data:
//   1. data/default.dat + data/gta.dat  -> daftar IDE & IMG
//   2. *.ide (section objs/tobj/anim)  -> Model ID <-> nama TXD
//   3. models/gta3.img, gta_int.img, IMG dari gta.dat, SAMP\*.img, modloader\**\*.img
//      + modloader\**\*.txd (override)  -> nama tekstur tiap TXD
//   4. Documents\GTA San Andreas User Files\SAMP\cache\** (0.3.DL) -> file apa pun yang
//      diawali header RenderWare Texture Dictionary (0x16), tanpa melihat ekstensi.
//
//  Nama tekstur dibaca dari rwID_STRUCT di dalam setiap Texture Native (raster) saja;
//  data piksel dilompati dengan seek sehingga scan selesai dalam hitungan detik.
// =====================================================================================

namespace satf {

// -------------------------------------------------------------------------------------
//  RenderWare chunk ID
// -------------------------------------------------------------------------------------
constexpr uint32_t kRwIdStruct            = 0x01;
constexpr uint32_t kRwIdString            = 0x02;
constexpr uint32_t kRwIdExtension         = 0x03;
constexpr uint32_t kRwIdTextureNative     = 0x15; // "raster" di dalam TXD
constexpr uint32_t kRwIdTextureDictionary = 0x16;

// -------------------------------------------------------------------------------------
//  IMG (VER2, GTA SA)
// -------------------------------------------------------------------------------------
struct ImgEntry
{
    std::string name;   // nama file di dalam arsip, mis. "lae2_ground.txd"
    uint64_t    offset; // byte
    uint32_t    size;   // byte
};

class ImgArchive
{
public:
    bool Open(const std::string& path);

    const std::vector<ImgEntry>& Entries() const { return entries_; }
    const FileReader&            Reader() const { return reader_; }
    const std::string&           Path() const { return path_; }

private:
    FileReader            reader_;
    std::vector<ImgEntry> entries_;
    std::string           path_;
};

// -------------------------------------------------------------------------------------
//  TXD
// -------------------------------------------------------------------------------------

// Mengambil seluruh nama tekstur dari TXD yang berada di [base, base + size) di dalam reader.
// Mendukung platform D3D8/D3D9 (PC), Xbox, dan PS2. True bila header TXD valid.
bool ParseTxdTextureNames(const FileReader& reader, uint64_t base, uint32_t size, std::vector<std::string>& outNames);

// True bila 4 byte pertama file = 0x00000016 dan ukuran chunk masuk akal.
bool LooksLikeTxdFile(const FileReader& reader);

// -------------------------------------------------------------------------------------
//  IDE / DAT
// -------------------------------------------------------------------------------------
struct IdeModel
{
    int32_t     id = 0;
    std::string modelName;
    std::string txdName;
};

// Menambahkan model dari section objs/tobj/anim ke `out`.
bool ParseIdeFile(const std::string& path, std::vector<IdeModel>& out);

// Mengambil baris "IDE <path>" dan "IMG <path>" dari default.dat / gta.dat.
bool ParseDatFile(const std::string& path, std::vector<std::string>& idePaths, std::vector<std::string>& imgPaths);

// -------------------------------------------------------------------------------------
//  Penemuan sumber data + fingerprint (untuk validasi cache)
// -------------------------------------------------------------------------------------
struct GameSources
{
    std::vector<std::string> datFiles;
    std::vector<std::string> ideFiles;
    std::vector<std::string> imgFiles;     // urutan prioritas rendah -> tinggi
    std::vector<std::string> looseTxds;    // modloader *.txd (prioritas tertinggi)
    std::vector<std::string> dlCacheFiles; // semua file di SAMP\cache (difilter header saat scan)
    std::string              dlCacheRoot;
    uint64_t                 fingerprint = 0;
};

bool LocateGameSources(const std::string& gameDir, GameSources& out, std::string& error);

// "<Documents>\GTA San Andreas User Files\SAMP\cache" (string kosong bila gagal).
std::string GetSampDlCacheDirectory();

// -------------------------------------------------------------------------------------
//  Binary cache: samp_tex_cache.bin
// -------------------------------------------------------------------------------------
namespace cache {

constexpr uint32_t kFormatVersion = 2;

enum class LoadResult
{
    Ok,
    Missing,
    Stale,  // fingerprint sumber berubah (file game / modloader / cache DL berubah)
    Corrupt
};

bool       Save(const std::string& path, uint64_t fingerprint, const std::vector<TextureEntry>& entries);
LoadResult Load(const std::string& path, uint64_t fingerprint, std::vector<TextureEntry>& out);

} // namespace cache

// -------------------------------------------------------------------------------------
//  TextureScanner: std::thread latar belakang, state dilindungi std::mutex.
//  Hasil dipublikasikan ke TextureDatabase (snapshot immutable) -> thread render tidak
//  pernah menunggu scanner.
// -------------------------------------------------------------------------------------
class TextureScanner
{
public:
    static TextureScanner& Get();

    // Muat cache bila valid, jika tidak scan penuh. No-op bila sedang berjalan.
    void Start(const std::string& gameDir);

    // Hapus samp_tex_cache.bin lalu scan penuh (tombol "Re-Scan Textures").
    void Rescan();

    // Dipanggil dari DllMain detach. Tidak pernah join di bawah loader lock.
    void Shutdown(bool processTerminating);

    bool IsRunning() const { return running_.load(std::memory_order_acquire); }

    ~TextureScanner();

private:
    TextureScanner() = default;
    TextureScanner(const TextureScanner&)            = delete;
    TextureScanner& operator=(const TextureScanner&) = delete;

    void Launch(bool forceRescan);
    void ThreadMain(std::string gameDir, bool forceRescan);
    bool RunFullScan(const GameSources& sources, std::vector<TextureEntry>& entries);
    bool ScanDlCache(const GameSources& sources, std::vector<TextureEntry>& entries);
    std::vector<std::string> CachePaths(const std::string& gameDir) const;
    bool IsCancelled() const { return cancel_.load(std::memory_order_acquire); }

    mutable std::mutex mutex_;
    std::thread        thread_;
    std::string        gameDir_;
    std::atomic<bool>  cancel_{false};
    std::atomic<bool>  running_{false};
};

} // namespace satf
