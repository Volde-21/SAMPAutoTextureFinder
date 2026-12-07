#pragma once
#include "data/TextureTypes.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace satf {

struct TextureList
{
    std::vector<TextureEntry> entries;
    bool                      isDemo = false;
};

enum class DbState : uint8_t
{
    Empty,
    Scanning,
    Ready,
    Failed
};

struct DbStatus
{
    DbState     state    = DbState::Empty;
    float       progress = 0.0f; // 0..1, hanya bermakna saat Scanning
    std::string message;
};

// Penyimpanan daftar tekstur yang thread-safe.
// Scanner (TAHAP 2, background thread) mem-publish list baru; UI (thread render) membaca
// snapshot immutable lewat shared_ptr sehingga tidak pernah ada lock saat menggambar.
class TextureDatabase
{
public:
    static TextureDatabase& Get();

    std::shared_ptr<const TextureList> Snapshot() const;
    uint64_t Generation() const { return generation_.load(std::memory_order_acquire); }

    void Publish(std::vector<TextureEntry> entries, bool isDemo);

    void     SetStatus(DbState state, float progress, std::string message);
    DbStatus Status() const;

    // Data contoh untuk menguji UI di TAHAP 1 (ditandai DEMO, tombol Apply dinonaktifkan).
    void LoadDemoData();

private:
    TextureDatabase();

    mutable std::mutex                 mutex_;
    std::shared_ptr<const TextureList> list_;
    DbStatus                           status_;
    std::atomic<uint64_t>              generation_{0};
};

} // namespace satf
