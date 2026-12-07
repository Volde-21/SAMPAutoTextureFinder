#include "scanner/FileReader.h"

namespace satf {

FileReader::~FileReader()
{
    Close();
}

FileReader::FileReader(FileReader&& other) noexcept
    : handle_(other.handle_), size_(other.size_)
{
    other.handle_ = INVALID_HANDLE_VALUE;
    other.size_   = 0;
}

FileReader& FileReader::operator=(FileReader&& other) noexcept
{
    if (this != &other)
    {
        Close();
        handle_       = other.handle_;
        size_         = other.size_;
        other.handle_ = INVALID_HANDLE_VALUE;
        other.size_   = 0;
    }
    return *this;
}

bool FileReader::Open(const std::string& path)
{
    Close();

    handle_ = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle_ == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle_, &size) || size.QuadPart < 0)
    {
        Close();
        return false;
    }
    size_ = static_cast<uint64_t>(size.QuadPart);
    return true;
}

void FileReader::Close()
{
    if (handle_ != INVALID_HANDLE_VALUE)
    {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
    size_ = 0;
}

bool FileReader::ReadAt(uint64_t offset, void* buffer, uint32_t size) const
{
    if (!IsOpen() || buffer == nullptr)
        return false;
    if (size == 0)
        return true;
    if (offset > size_ || size_ - offset < size)
        return false;

    OVERLAPPED overlapped{};
    overlapped.Offset     = static_cast<DWORD>(offset & 0xFFFFFFFFull);
    overlapped.OffsetHigh = static_cast<DWORD>(offset >> 32);

    DWORD read = 0;
    if (!ReadFile(handle_, buffer, size, &read, &overlapped))
        return false;
    return read == size;
}

bool FileReader::ReadAll(std::vector<uint8_t>& out, uint64_t maxSize) const
{
    out.clear();
    if (!IsOpen() || size_ > maxSize)
        return false;
    out.resize(static_cast<size_t>(size_));
    if (size_ == 0)
        return true;
    return ReadAt(0, out.data(), static_cast<uint32_t>(size_));
}

} // namespace satf
