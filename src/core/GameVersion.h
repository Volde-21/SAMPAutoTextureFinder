#pragma once
#include <windows.h>

namespace satf::game {

bool IsGtaSa10US();
bool IsGtaSa10EU();

// HWND jendela game dari RsGlobal (nullptr bila belum siap).
HWND ReadGameWindow();

} // namespace satf::game
