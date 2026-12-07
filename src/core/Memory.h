#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace satf::mem {

// Membaca memori dengan proteksi SEH. Mengembalikan false bila alamat tidak valid.
bool Read(uintptr_t address, void* out, size_t size);

// Menulis memori kode/data dengan VirtualProtect + FlushInstructionCache.
bool Write(uintptr_t address, const void* data, size_t size);

template <typename T>
bool ReadValue(uintptr_t address, T& out)
{
    return Read(address, &out, sizeof(T));
}

// Patch byte yang dapat di-restore. Byte asli dibaca saat Apply() sehingga
// patch selalu dikembalikan ke kondisi persis sebelum dipasang.
class Patch
{
public:
    // expected: pola byte asli yang harus cocok sebelum patch dipasang.
    // Nilai -1 = wildcard. Kosong = tidak ada validasi.
    Patch() = default;
    Patch(uintptr_t address, std::vector<uint8_t> bytes, std::vector<int> expected = {});

    bool Apply();
    bool Restore();
    bool IsApplied() const { return applied_; }
    uintptr_t Address() const { return address_; }

private:
    uintptr_t            address_ = 0;
    std::vector<uint8_t> patch_;
    std::vector<uint8_t> original_;
    std::vector<int>     expected_;
    bool                 applied_ = false;
};

} // namespace satf::mem
