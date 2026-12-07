#pragma once
#include <imgui.h>

namespace satf::theme {

void Apply();

// Memuat font Segoe UI (fallback font default ImGui). Dipanggil sekali setelah CreateContext.
void LoadFonts();

constexpr ImU32 kAccent        = IM_COL32(64, 156, 255, 255);
constexpr ImU32 kAccentHover   = IM_COL32(94, 174, 255, 255);
constexpr ImU32 kAccentActive  = IM_COL32(40, 128, 230, 255);
constexpr ImU32 kCardBg        = IM_COL32(28, 32, 40, 255);
constexpr ImU32 kCardBorder    = IM_COL32(52, 58, 70, 255);
constexpr ImU32 kCheckerDark   = IM_COL32(38, 42, 50, 255);
constexpr ImU32 kCheckerLight  = IM_COL32(50, 55, 65, 255);
constexpr ImU32 kTextMuted     = IM_COL32(150, 158, 172, 255);
constexpr ImU32 kSuccess       = IM_COL32(72, 199, 116, 255);
constexpr ImU32 kWarning       = IM_COL32(255, 190, 70, 255);
constexpr ImU32 kError         = IM_COL32(240, 85, 85, 255);
constexpr ImU32 kToastBg       = IM_COL32(20, 24, 30, 235);

} // namespace satf::theme
