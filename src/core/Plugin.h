#pragma once
#include <windows.h>

namespace satf::Plugin {

constexpr const char* kName    = "SA-MP Auto Texture Finder";
constexpr const char* kVersion = "1.0.0";

// Dipanggil dari DllMain(DLL_PROCESS_ATTACH). Hanya membuat bootstrap thread.
void Start(HMODULE module);

// Dipanggil dari DllMain(DLL_PROCESS_DETACH).
// processTerminating = true saat game keluar -> OS yang membereskan, kita tidak menyentuh apa pun.
void Stop(bool processTerminating);

// Menampilkan/menyembunyikan panel + mengunci input game. Wajib di thread game.
void SetOverlayVisible(bool visible);
bool IsOverlayVisible();

} // namespace satf::Plugin
