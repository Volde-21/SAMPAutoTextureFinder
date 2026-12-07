#include "ui/Theme.h"
#include "core/Log.h"
#include "core/Paths.h"

#include <windows.h>
#include <string>

namespace satf::theme {

void Apply()
{
    ImGuiStyle& style = ImGui::GetStyle();
    ImGui::StyleColorsDark(&style);

    style.WindowRounding    = 8.0f;
    style.ChildRounding     = 6.0f;
    style.FrameRounding     = 5.0f;
    style.PopupRounding     = 6.0f;
    style.GrabRounding      = 5.0f;
    style.ScrollbarRounding = 8.0f;
    style.TabRounding       = 5.0f;
    style.WindowPadding     = ImVec2(12.0f, 12.0f);
    style.FramePadding      = ImVec2(8.0f, 5.0f);
    style.ItemSpacing       = ImVec2(8.0f, 7.0f);
    style.ItemInnerSpacing  = ImVec2(6.0f, 4.0f);
    style.ScrollbarSize     = 14.0f;
    style.WindowBorderSize  = 1.0f;
    style.ChildBorderSize   = 1.0f;
    style.FrameBorderSize   = 0.0f;
    style.WindowTitleAlign  = ImVec2(0.5f, 0.5f);

    ImVec4* c = style.Colors;
    c[ImGuiCol_Text]                 = ImVec4(0.92f, 0.94f, 0.97f, 1.00f);
    c[ImGuiCol_TextDisabled]         = ImVec4(0.55f, 0.58f, 0.64f, 1.00f);
    c[ImGuiCol_WindowBg]             = ImVec4(0.08f, 0.09f, 0.12f, 0.97f);
    c[ImGuiCol_ChildBg]              = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_PopupBg]              = ImVec4(0.10f, 0.11f, 0.14f, 0.98f);
    c[ImGuiCol_Border]               = ImVec4(0.20f, 0.23f, 0.28f, 1.00f);
    c[ImGuiCol_FrameBg]              = ImVec4(0.14f, 0.16f, 0.20f, 1.00f);
    c[ImGuiCol_FrameBgHovered]       = ImVec4(0.18f, 0.21f, 0.27f, 1.00f);
    c[ImGuiCol_FrameBgActive]        = ImVec4(0.21f, 0.25f, 0.32f, 1.00f);
    c[ImGuiCol_TitleBg]              = ImVec4(0.07f, 0.08f, 0.10f, 1.00f);
    c[ImGuiCol_TitleBgActive]        = ImVec4(0.10f, 0.12f, 0.16f, 1.00f);
    c[ImGuiCol_TitleBgCollapsed]     = ImVec4(0.07f, 0.08f, 0.10f, 1.00f);
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.06f, 0.07f, 0.09f, 1.00f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.22f, 0.25f, 0.31f, 1.00f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.28f, 0.32f, 0.40f, 1.00f);
    c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.25f, 0.61f, 1.00f, 1.00f);
    c[ImGuiCol_CheckMark]            = ImVec4(0.25f, 0.61f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrab]           = ImVec4(0.25f, 0.61f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrabActive]     = ImVec4(0.37f, 0.68f, 1.00f, 1.00f);
    c[ImGuiCol_Button]               = ImVec4(0.17f, 0.20f, 0.25f, 1.00f);
    c[ImGuiCol_ButtonHovered]        = ImVec4(0.25f, 0.61f, 1.00f, 0.85f);
    c[ImGuiCol_ButtonActive]         = ImVec4(0.16f, 0.50f, 0.90f, 1.00f);
    c[ImGuiCol_Header]               = ImVec4(0.25f, 0.61f, 1.00f, 0.35f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.25f, 0.61f, 1.00f, 0.60f);
    c[ImGuiCol_HeaderActive]         = ImVec4(0.25f, 0.61f, 1.00f, 0.80f);
    c[ImGuiCol_Separator]            = ImVec4(0.20f, 0.23f, 0.28f, 1.00f);
    c[ImGuiCol_ResizeGrip]           = ImVec4(0.25f, 0.61f, 1.00f, 0.20f);
    c[ImGuiCol_ResizeGripHovered]    = ImVec4(0.25f, 0.61f, 1.00f, 0.60f);
    c[ImGuiCol_ResizeGripActive]     = ImVec4(0.25f, 0.61f, 1.00f, 0.90f);
    c[ImGuiCol_PlotHistogram]        = ImVec4(0.25f, 0.61f, 1.00f, 1.00f);
    c[ImGuiCol_TextSelectedBg]       = ImVec4(0.25f, 0.61f, 1.00f, 0.35f);
}

void LoadFonts()
{
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    char windowsDir[MAX_PATH] = {};
    const UINT length = GetWindowsDirectoryA(windowsDir, MAX_PATH);
    if (length > 0 && length < MAX_PATH)
    {
        const std::string fontPath = paths::Join(paths::Join(windowsDir, "Fonts"), "segoeui.ttf");
        if (paths::FileExists(fontPath) && io.Fonts->AddFontFromFileTTF(fontPath.c_str(), 17.0f) != nullptr)
        {
            SATF_LOG("Font dimuat: %s", fontPath.c_str());
            return;
        }
    }

    io.Fonts->AddFontDefault();
    SATF_LOG("Font Segoe UI tidak ditemukan, memakai font default ImGui");
}

} // namespace satf::theme
