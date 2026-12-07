#include "samp/SampBridge.h"
#include "core/Log.h"
#include "core/Memory.h"

#include <windows.h>
#include <cstring>

namespace satf {

namespace {

struct VersionEntry
{
    uint32_t    entryPoint;     // AddressOfEntryPoint samp.dll
    SampVersion version;
    const char* name;
    uint32_t    inputPtrOffset; // offset pointer CInput* (0 = tidak didukung)
    uint32_t    sendOffset;     // offset CInput::Send(const char*)
};

// Hanya versi dengan offset yang diketahui yang diberi kemampuan kirim command:
//  - 0.3.7-R1 / R3-1 : offset publik CInput (RefInputBox) + CInput::Send.
//  - 0.3.DL-R1       : Input Info Pointer = *(DWORD*)(samp + 0x2ACA14), SendCommand = samp + 0x69340.
// Versi lain tetap terdeteksi (untuk ditampilkan) dan "Apply" otomatis jatuh ke clipboard.
// Entry point samp.dll selalu ditulis ke log, sehingga versi yang tidak cocok mudah diperiksa.
constexpr VersionEntry kVersions[] = {
    {0x31DF13, SampVersion::R1,    "0.3.7-R1",   0x21A0E8, 0x65C60},
    {0x3195DD, SampVersion::R2,    "0.3.7-R2",   0,        0},
    {0x0CC4D0, SampVersion::R3_1,  "0.3.7-R3-1", 0x26E8CC, 0x69190},
    {0x0CBCB0, SampVersion::R4,    "0.3.7-R4",   0,        0},
    {0x0CBCD0, SampVersion::R4_2,  "0.3.7-R4-2", 0,        0},
    {0x0CBC90, SampVersion::R5_1,  "0.3.7-R5-1", 0,        0},
    {0x0FDB60, SampVersion::DL_R1, "0.3.DL-R1",  0x2ACA14, 0x69340}, // offset dari user (TAHAP 4)
};

using CInputSend_t = void(__thiscall*)(void* input, const char* text);

struct DetectCache
{
    bool                found  = false;
    uintptr_t           base   = 0;
    const VersionEntry* entry  = nullptr;
    uint32_t            rawEp  = 0;
};

DetectCache g_cache;

bool SafeCallSend(uintptr_t function, void* input, const char* text)
{
    __try
    {
        reinterpret_cast<CInputSend_t>(function)(input, text);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void DetectNow()
{
    if (g_cache.found)
        return;

    const HMODULE module = GetModuleHandleA("samp.dll");
    if (module == nullptr)
        return;

    const uintptr_t base = reinterpret_cast<uintptr_t>(module);
    IMAGE_DOS_HEADER dos{};
    if (!mem::ReadValue(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE)
        return;

    IMAGE_NT_HEADERS32 nt{};
    if (!mem::ReadValue(base + static_cast<uintptr_t>(dos.e_lfanew), nt) || nt.Signature != IMAGE_NT_SIGNATURE)
        return;

    g_cache.found = true;
    g_cache.base  = base;
    g_cache.rawEp = nt.OptionalHeader.AddressOfEntryPoint;

    for (const VersionEntry& entry : kVersions)
    {
        if (entry.entryPoint == g_cache.rawEp)
        {
            g_cache.entry = &entry;
            break;
        }
    }

    SATF_LOG("samp.dll terdeteksi di %p, entry point 0x%X -> %s", module, g_cache.rawEp,
             g_cache.entry != nullptr ? g_cache.entry->name : "versi tidak dikenal");
}

bool IsSafeCommandText(const std::string& command)
{
    if (command.size() < 2 || command.size() > 127 || command[0] != '/')
        return false;
    for (const char ch : command)
    {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7F)
            return false;
    }
    return true;
}

} // namespace

SampInfo SampBridge::Detect()
{
    DetectNow();

    SampInfo info;
    if (!g_cache.found)
        return info;

    if (g_cache.entry == nullptr)
    {
        info.version        = SampVersion::Unknown;
        info.name           = "unknown";
        info.canSendCommand = false;
        return info;
    }

    info.version        = g_cache.entry->version;
    info.name           = g_cache.entry->name;
    info.canSendCommand = g_cache.entry->inputPtrOffset != 0 && g_cache.entry->sendOffset != 0;
    return info;
}

bool SampBridge::SendCommand(const std::string& command, std::string* error)
{
    auto fail = [error](const char* reason) {
        if (error != nullptr)
            *error = reason;
        return false;
    };

    if (!IsSafeCommandText(command))
        return fail("teks command tidak valid");

    const SampInfo info = Detect();
    if (info.version == SampVersion::NotLoaded)
        return fail("samp.dll tidak dimuat");
    if (!info.canSendCommand)
        return fail("versi SA-MP belum didukung untuk Apply");

    void* input = nullptr;
    if (!mem::ReadValue(g_cache.base + g_cache.entry->inputPtrOffset, input) || input == nullptr)
        return fail("CInput SA-MP belum siap");

    char buffer[128] = {};
    std::memcpy(buffer, command.c_str(), command.size());

    if (!SafeCallSend(g_cache.base + g_cache.entry->sendOffset, input, buffer))
    {
        SATF_LOG("SampBridge: exception saat CInput::Send");
        return fail("exception saat mengirim command");
    }

    SATF_LOG("SampBridge: command terkirim: %s", buffer);
    return true;
}

} // namespace satf
