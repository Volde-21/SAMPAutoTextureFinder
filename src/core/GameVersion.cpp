#include "core/GameVersion.h"
#include "core/GameAddresses.h"
#include "core/Memory.h"

#include <cstdint>

namespace satf::game {

bool IsGtaSa10US()
{
    uint32_t value = 0;
    return mem::ReadValue(kVersionCheckUS, value) && value == kVersionMagic;
}

bool IsGtaSa10EU()
{
    uint32_t value = 0;
    return mem::ReadValue(kVersionCheckEU, value) && value == kVersionMagic;
}

HWND ReadGameWindow()
{
    uintptr_t psGlobal = 0;
    if (!mem::ReadValue(kRsGlobalPs, psGlobal) || psGlobal == 0)
        return nullptr;

    HWND hwnd = nullptr;
    if (!mem::ReadValue(psGlobal, hwnd))
        return nullptr;
    return (hwnd != nullptr && IsWindow(hwnd)) ? hwnd : nullptr;
}

} // namespace satf::game
