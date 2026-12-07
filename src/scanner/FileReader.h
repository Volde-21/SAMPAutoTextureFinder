#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace satf {

// Pembaca file read-only berbasis Win32 dengan baca posisi (ReadAt) yang tidak bergantung
// pada file pointer. Dibuka dengan FILE_SHARE_READ|WRITE agar tidak bentrok dengan game
// yang sedang membuka gta3.img. Handle selalu ditutup oleh destructor (RAII).
class FileReader
{
public:
    FileReader() = default;
    ~FileReader();

    FileReader(const FileReader&)            = delete;
    FileReader& operator=(const FileReader&) = delete;
    FileReader(FileReader&& other) noexcept;
    FileReader& operator=(FileReader&& other) noexcept;

    bool Open(const std::string& path);
    void Close();

    bool     IsOpen() const { return handle_ != INVALID_HANDLE_VALUE; }
    uint64_t Size() const { return size_; }

    // Membaca tepat `size` byte dari `offset`. False bila di luar file atau gagal.
    bool ReadAt(uint64_t offset, void* buffer, uint32_t size) const;

    // Membaca seluruh file (gagal bila lebih besar dari maxSize).
    bool ReadAll(std::vector<uint8_t>& out, uint64_t maxSize) const;

private:
    HANDLE   handle_ = INVALID_HANDLE_VALUE;
    uint64_t size_   = 0;
};

} // namespace satf
