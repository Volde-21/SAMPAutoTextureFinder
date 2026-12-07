#pragma once
#include <cstdint>
#include <string>

namespace satf {

enum class SampVersion : uint8_t
{
    NotLoaded,
    R1,
    R2,
    R3_1,
    R4,
    R4_2,
    R5_1,
    DL_R1,
    Unknown
};

struct SampInfo
{
    SampVersion version        = SampVersion::NotLoaded;
    const char* name           = "not loaded";
    bool        canSendCommand = false;
};

// Jembatan ke samp.dll. Semua fungsi WAJIB dipanggil dari thread game (EndScene/WndProc).
class SampBridge
{
public:
    static SampInfo Detect();

    // Mengirim "/command ..." lewat CInput::Send milik SA-MP (sama seperti mengetik di chat).
    // Mengembalikan false + alasan bila versi tidak didukung / input tidak valid.
    static bool SendCommand(const std::string& command, std::string* error);
};

} // namespace satf
