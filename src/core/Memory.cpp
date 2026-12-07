#include "core/Memory.h"
#include "core/Log.h"

#include <windows.h>
#include <cstring>
#include <utility>

namespace satf::mem {

namespace {

// Dipisah agar __try tidak bercampur dengan objek C++ yang butuh unwinding (C2712).
bool SehCopy(void* dst, const void* src, size_t size)
{
    __try
    {
        std::memcpy(dst, src, size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

} // namespace

bool Read(uintptr_t address, void* out, size_t size)
{
    if (address == 0 || out == nullptr || size == 0)
        return false;
    return SehCopy(out, reinterpret_cast<const void*>(address), size);
}

bool Write(uintptr_t address, const void* data, size_t size)
{
    if (address == 0 || data == nullptr || size == 0)
        return false;

    void* target = reinterpret_cast<void*>(address);
    DWORD oldProtect = 0;
    if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &oldProtect))
        return false;

    const bool ok = SehCopy(target, data, size);

    DWORD unused = 0;
    VirtualProtect(target, size, oldProtect, &unused);
    FlushInstructionCache(GetCurrentProcess(), target, size);
    return ok;
}

Patch::Patch(uintptr_t address, std::vector<uint8_t> bytes, std::vector<int> expected)
    : address_(address), patch_(std::move(bytes)), expected_(std::move(expected))
{
}

bool Patch::Apply()
{
    if (applied_)
        return true;
    if (address_ == 0 || patch_.empty())
        return false;

    original_.assign(patch_.size(), 0);
    if (!Read(address_, original_.data(), original_.size()))
    {
        SATF_LOG("Patch 0x%08X: gagal membaca byte asli", static_cast<unsigned>(address_));
        return false;
    }

    for (size_t i = 0; i < expected_.size() && i < original_.size(); ++i)
    {
        if (expected_[i] >= 0 && original_[i] != static_cast<uint8_t>(expected_[i]))
        {
            SATF_LOG("Patch 0x%08X: byte asli tidak cocok di offset %u (0x%02X != 0x%02X), dilewati",
                     static_cast<unsigned>(address_), static_cast<unsigned>(i),
                     static_cast<unsigned>(original_[i]), static_cast<unsigned>(expected_[i]));
            return false;
        }
    }

    if (!Write(address_, patch_.data(), patch_.size()))
    {
        SATF_LOG("Patch 0x%08X: gagal menulis", static_cast<unsigned>(address_));
        return false;
    }

    applied_ = true;
    return true;
}

bool Patch::Restore()
{
    if (!applied_)
        return true;
    if (!Write(address_, original_.data(), original_.size()))
    {
        SATF_LOG("Patch 0x%08X: gagal restore", static_cast<unsigned>(address_));
        return false;
    }
    applied_ = false;
    return true;
}

} // namespace satf::mem
