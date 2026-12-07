#include "ui/TextureBrowser.h"
#include "samp/SampBridge.h"
#include "ui/Theme.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace satf {

namespace {

std::string Ellipsize(const std::string& text, float maxWidth, bool& truncated)
{
    truncated = false;
    if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth)
        return text;

    truncated = true;
    const float dotsWidth = ImGui::CalcTextSize("...").x;
    size_t length = text.size();
    while (length > 0 && ImGui::CalcTextSize(text.c_str(), text.c_str() + length).x + dotsWidth > maxWidth)
        --length;
    return text.substr(0, length) + "...";
}

std::vector<std::string> SplitSearchTokens(const char* query)
{
    std::vector<std::string> tokens;
    const std::string lower = ToLowerAscii(query);
    size_t pos = 0;
    while (pos < lower.size())
    {
        while (pos < lower.size() && (lower[pos] == ' ' || lower[pos] == '\t'))
            ++pos;
        const size_t start = pos;
        while (pos < lower.size() && lower[pos] != ' ' && lower[pos] != '\t')
            ++pos;
        if (pos > start)
            tokens.emplace_back(lower.substr(start, pos - start));
    }
    return tokens;
}

void DrawPlaceholder(ImDrawList* drawList, const ImVec2& a, const ImVec2& b, const char* label)
{
    constexpr int kCells = 8;
    const float cellW = (b.x - a.x) / kCells;
    const float cellH = (b.y - a.y) / kCells;

    drawList->AddRectFilled(a, b, theme::kCheckerDark);
    for (int y = 0; y < kCells; ++y)
    {
        for (int x = (y & 1); x < kCells; x += 2)
        {
            const ImVec2 p0(a.x + x * cellW, a.y + y * cellH);
            drawList->AddRectFilled(p0, ImVec2(p0.x + cellW, p0.y + cellH), theme::kCheckerLight);
        }
    }

    if (label == nullptr || label[0] == '\0')
        return;

    const ImVec2 textSize = ImGui::CalcTextSize(label);
    const ImVec2 textPos(a.x + (b.x - a.x - textSize.x) * 0.5f, a.y + (b.y - a.y - textSize.y) * 0.5f);
    drawList->AddRectFilled(ImVec2(textPos.x - 6.0f, textPos.y - 3.0f),
                            ImVec2(textPos.x + textSize.x + 6.0f, textPos.y + textSize.y + 3.0f),
                            IM_COL32(0, 0, 0, 150), 4.0f);
    drawList->AddText(textPos, theme::kTextMuted, label);
}

} // namespace

TextureBrowser::TextureBrowser(TextureDatabase& database, IThumbnailProvider& thumbnails)
    : db_(database), thumbs_(thumbnails)
{
}

void TextureBrowser::SetOpen(bool open)
{
    if (open && !open_)
        focusSearch_ = true;
    open_ = open;
}

int TextureBrowser::PerPage() const
{
    const int index = std::clamp(perPageIndex_, 0, 3);
    return kPerPageOptions[index];
}

int TextureBrowser::TotalPages() const
{
    const int count = static_cast<int>(filtered_.size());
    const int per   = PerPage();
    return std::max(1, (count + per - 1) / per);
}

float TextureBrowser::CardHeight() const
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const float textLine    = ImGui::GetTextLineHeight();
    const float frame       = ImGui::GetFrameHeight();
    // Baris Model ID setinggi frame (memuat kolom input untuk entri 0.3.DL), lalu TXD + Texture,
    // lalu dua baris tombol.
    return kCardPadding * 2.0f
         + kThumbSize + style.ItemSpacing.y
         + frame + style.ItemSpacing.y
         + 2.0f * (textLine + style.ItemSpacing.y)
         + frame + style.ItemSpacing.y + frame
         + 2.0f;
}

void TextureBrowser::ClampPage()
{
    page_ = std::clamp(page_, 0, TotalPages() - 1);
}

void TextureBrowser::ResetToFirstPage()
{
    page_           = 0;
    scrollToTop_    = true;
    filterDirty_    = true;
    pageCacheDirty_ = true;
}

void TextureBrowser::SyncWithDatabase()
{
    const uint64_t generation = db_.Generation();
    if (generation == snapshotGeneration_ && snapshot_)
        return;

    snapshot_           = db_.Snapshot();
    snapshotGeneration_ = generation;

    categoryCounts_.fill(0);
    if (snapshot_)
    {
        categoryCounts_[0] = static_cast<int>(snapshot_->entries.size());
        for (const TextureEntry& entry : snapshot_->entries)
            ++categoryCounts_[static_cast<size_t>(entry.category) + 1];
    }

    filterDirty_    = true;
    pageCacheDirty_ = true;
}

void TextureBrowser::RebuildFilter()
{
    filtered_.clear();
    filterDirty_    = false;
    pageCacheDirty_ = true;

    if (!snapshot_)
    {
        ClampPage();
        return;
    }

    const std::vector<std::string> tokens = SplitSearchTokens(search_);
    const bool filterCategory = categoryIndex_ > 0;
    const TexCategory wanted  = filterCategory ? static_cast<TexCategory>(categoryIndex_ - 1) : TexCategory::Other;

    std::unordered_set<uint64_t> seen;
    if (hideDuplicates_)
        seen.reserve(snapshot_->entries.size());

    filtered_.reserve(snapshot_->entries.size());
    const auto& entries = snapshot_->entries;
    for (uint32_t i = 0; i < static_cast<uint32_t>(entries.size()); ++i)
    {
        const TextureEntry& entry = entries[i];
        if (filterCategory && entry.category != wanted)
            continue;

        bool match = true;
        for (const std::string& token : tokens)
        {
            if (entry.searchKey.find(token) == std::string::npos)
            {
                match = false;
                break;
            }
        }
        if (!match)
            continue;

        if (hideDuplicates_ && !seen.insert(entry.dedupeKey).second)
            continue;

        filtered_.push_back(i);
    }

    ClampPage();
}

void TextureBrowser::RebuildPageCache()
{
    pageCache_.clear();
    pageCacheDirty_ = false;
    if (!snapshot_)
        return;

    ClampPage();
    const int per   = PerPage();
    const int count = static_cast<int>(filtered_.size());
    const int start = page_ * per;
    const int end   = std::min(count, start + per);
    if (start >= end)
        return;

    const float maxWidth = kCardWidth - kCardPadding * 2.0f - 2.0f;
    pageCache_.reserve(static_cast<size_t>(end - start));

    for (int k = start; k < end; ++k)
    {
        CardCache card;
        card.entryIndex = filtered_[static_cast<size_t>(k)];
        const TextureEntry& entry = snapshot_->entries[card.entryIndex];

        card.idLabel  = entry.modelId < 0 ? std::string("Model ID: ? (DL)") : "Model ID: " + std::to_string(entry.modelId);
        card.txdLabel = Ellipsize("TXD: " + entry.txdName, maxWidth, card.txdTruncated);
        card.texLabel = Ellipsize("Texture: " + entry.textureName, maxWidth, card.texTruncated);
        pageCache_.push_back(std::move(card));
    }
}

void TextureBrowser::Draw()
{
    if (!open_)
        return;

    SyncWithDatabase();
    thumbs_.BeginFrame();

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f, viewport->Pos.y + viewport->Size.y * 0.5f),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(viewport->Size.x * 0.8f, viewport->Size.y * 0.8f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(600.0f, 420.0f), ImVec2(FLT_MAX, FLT_MAX));

    bool keepOpen = true;
    if (ImGui::Begin("SA-MP Auto Texture Finder###SATF_Main", &keepOpen, ImGuiWindowFlags_NoCollapse))
    {
        panelPos_  = ImGui::GetWindowPos();
        panelSize_ = ImGui::GetWindowSize();

        DrawStatusLine();
        ImGui::Separator();
        DrawToolbar();

        if (filterDirty_)
            RebuildFilter();
        if (pageCacheDirty_)
            RebuildPageCache();

        ImGui::Separator();

        const ImGuiStyle& style = ImGui::GetStyle();
        const float footerHeight = style.ItemSpacing.y + 1.0f + style.ItemSpacing.y + ImGui::GetFrameHeight();
        float gridHeight = ImGui::GetContentRegionAvail().y - footerHeight;
        gridHeight = std::max(gridHeight, CardHeight() * 0.5f);

        DrawGrid(gridHeight);
        ImGui::Separator();
        DrawFooter();
    }
    ImGui::End();

    if (!keepOpen)
        open_ = false;

    DrawToast();
}

void TextureBrowser::DrawStatusLine()
{
    const DbStatus status = db_.Status();

    ImU32 color = theme::kTextMuted;
    const char* tag = "EMPTY";
    switch (status.state)
    {
    case DbState::Ready:    color = theme::kSuccess;   tag = "READY";    break;
    case DbState::Scanning: color = theme::kWarning;   tag = "SCANNING"; break;
    case DbState::Failed:   color = theme::kError;     tag = "ERROR";    break;
    case DbState::Empty:    color = theme::kTextMuted; tag = "EMPTY";    break;
    }

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(color), "[%s]", tag);
    ImGui::SameLine();
    ImGui::TextUnformatted(status.message.c_str());

    if (status.state == DbState::Scanning)
    {
        ImGui::SameLine();
        ImGui::ProgressBar(std::clamp(status.progress, 0.0f, 1.0f), ImVec2(180.0f, 0.0f));
    }

    if (snapshot_ && snapshot_->isDemo)
    {
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kWarning), "DEMO");
    }

    const SampInfo samp = SampBridge::Detect();
    char right[160];
    std::snprintf(right, sizeof(right), "SA-MP: %s%s  |  F5: Toggle  |  ESC: Close", samp.name,
                  (samp.version != SampVersion::NotLoaded && !samp.canSendCommand) ? " (Apply -> clipboard)" : "");

    ImGui::SameLine();
    const float rightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(right).x;
    if (rightX > ImGui::GetCursorPosX())
        ImGui::SetCursorPosX(rightX);
    ImGui::TextDisabled("%s", right);
}

void TextureBrowser::DrawToolbar()
{
    const ImGuiStyle& style = ImGui::GetStyle();
    constexpr float kCategoryWidth = 210.0f;

    // Baris 1: Search + Kategori
    ImGui::SetNextItemWidth(-(kCategoryWidth + style.ItemSpacing.x));
    if (focusSearch_)
    {
        ImGui::SetKeyboardFocusHere();
        focusSearch_ = false;
    }
    if (ImGui::InputTextWithHint("##search", "Search texture name, TXD, or Model ID...", search_, sizeof(search_)))
        ResetToFirstPage();

    ImGui::SameLine();
    ImGui::SetNextItemWidth(kCategoryWidth);

    char preview[64];
    if (categoryIndex_ == 0)
        std::snprintf(preview, sizeof(preview), "All Categories (%d)", categoryCounts_[0]);
    else
        std::snprintf(preview, sizeof(preview), "%s (%d)",
                      CategoryName(static_cast<TexCategory>(categoryIndex_ - 1)), categoryCounts_[static_cast<size_t>(categoryIndex_)]);

    if (ImGui::BeginCombo("##category", preview))
    {
        for (int i = 0; i <= kCategoryCount; ++i)
        {
            char label[64];
            if (i == 0)
                std::snprintf(label, sizeof(label), "All Categories (%d)", categoryCounts_[0]);
            else
                std::snprintf(label, sizeof(label), "%s (%d)", CategoryName(static_cast<TexCategory>(i - 1)),
                              categoryCounts_[static_cast<size_t>(i)]);

            const bool selected = (i == categoryIndex_);
            if (ImGui::Selectable(label, selected) && !selected)
            {
                categoryIndex_ = i;
                ResetToFirstPage();
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    // Baris 2: Show entries + Hide duplicates + Reset
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Show");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    if (ImGui::Combo("##perpage", &perPageIndex_, "10\0" "20\0" "50\0" "100\0"))
        ResetToFirstPage();
    ImGui::SameLine();
    ImGui::TextUnformatted("entries");

    ImGui::SameLine(0.0f, 24.0f);
    if (ImGui::Checkbox("Hide Duplicates", &hideDuplicates_))
        ResetToFirstPage();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Sembunyikan pasangan TXD + Texture yang sama dari model berbeda");

    ImGui::SameLine(0.0f, 24.0f);
    if (ImGui::Button("Reset Filters"))
    {
        search_[0]      = '\0';
        categoryIndex_  = 0;
        perPageIndex_   = 1;
        hideDuplicates_ = false;
        ResetToFirstPage();
    }

    ImGui::SameLine();
    const bool scanning = db_.Status().state == DbState::Scanning;
    ImGui::BeginDisabled(scanning || !onRescan_);
    if (ImGui::Button("Re-Scan Textures"))
    {
        onRescan_();
        ShowToast("Cache lama dihapus, scan ulang berjalan di background...", false);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::SetTooltip("%s", scanning ? "Scan sedang berjalan..."
                                         : "Hapus samp_tex_cache.bin lalu scan ulang IDE/IMG/modloader/cache 0.3.DL.\n"
                                           "Gunakan setelah masuk server 0.3.DL baru.");
    }
}

void TextureBrowser::DrawGrid(float height)
{
    ImGui::BeginChild("##grid", ImVec2(0.0f, height), ImGuiChildFlags_None, ImGuiWindowFlags_None);

    if (scrollToTop_)
    {
        ImGui::SetScrollY(0.0f);
        scrollToTop_ = false;
    }

    if (pageCache_.empty())
    {
        const char* message = (snapshot_ && !snapshot_->entries.empty())
                                  ? "Tidak ada tekstur yang cocok dengan filter."
                                  : "Database tekstur masih kosong.";
        const ImVec2 size  = ImGui::CalcTextSize(message);
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        ImGui::SetCursorPos(ImVec2(std::max(0.0f, (avail.x - size.x) * 0.5f), std::max(0.0f, (avail.y - size.y) * 0.5f)));
        ImGui::TextDisabled("%s", message);
        ImGui::EndChild();
        return;
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const float avail      = ImGui::GetContentRegionAvail().x;
    const int   columns    = std::max(1, static_cast<int>((avail + style.ItemSpacing.x) / (kCardWidth + style.ItemSpacing.x)));
    const int   count      = static_cast<int>(pageCache_.size());
    const int   rows       = (count + columns - 1) / columns;
    const float cardHeight = CardHeight();
    const float gridWidth  = columns * kCardWidth + (columns - 1) * style.ItemSpacing.x;
    const float offsetX    = std::max(0.0f, (avail - gridWidth) * 0.5f);

    // Hanya baris yang terlihat yang digambar (dan diminta thumbnail-nya).
    ImGuiListClipper clipper;
    clipper.Begin(rows, cardHeight + style.ItemSpacing.y);
    while (clipper.Step())
    {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
        {
            for (int col = 0; col < columns; ++col)
            {
                const int index = row * columns + col;
                if (index >= count)
                    break;

                if (col == 0)
                {
                    if (offsetX > 0.0f)
                        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offsetX);
                }
                else
                {
                    ImGui::SameLine();
                }
                DrawCard(pageCache_[static_cast<size_t>(index)], cardHeight);
            }
        }
    }
    clipper.End();

    ImGui::EndChild();
}

void TextureBrowser::DrawCard(const CardCache& card, float cardHeight)
{
    const TextureEntry& entry = snapshot_->entries[card.entryIndex];

    ImGui::PushID(static_cast<int>(card.entryIndex));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPadding, kCardPadding));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::kCardBg);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::kCardBorder);
    ImGui::BeginChild("##card", ImVec2(kCardWidth, cardHeight), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();

    const float inner = ImGui::GetContentRegionAvail().x;

    // ---------- Thumbnail (UV dari Dynamic Atlas TextureManager) ----------
    {
        const ImVec2 cursor = ImGui::GetCursorScreenPos();
        const float  x0     = cursor.x + std::max(0.0f, (inner - kThumbSize) * 0.5f);
        const ImVec2 a(x0, cursor.y);
        const ImVec2 b(x0 + kThumbSize, cursor.y + kThumbSize);
        ImDrawList* drawList = ImGui::GetWindowDrawList();

        // Hanya dipanggil untuk kartu yang terlihat (ImGuiListClipper di DrawGrid).
        ThumbnailView view;
        const ThumbState state = thumbs_.Acquire(entry, view);

        if (state == ThumbState::Ready && view.texture != 0)
        {
            // Latar kotak-kotak agar tekstur beralpha (kaca, pagar) tetap terlihat.
            DrawPlaceholder(drawList, a, b, "");
            ImGui::SetCursorScreenPos(a);
            ImGui::Image(view.texture, ImVec2(kThumbSize, kThumbSize), view.uv0, view.uv1);
        }
        else
        {
            DrawPlaceholder(drawList, a, b, state == ThumbState::Pending ? "Loading..." : "No Preview");
            ImGui::SetCursorScreenPos(a);
            ImGui::Dummy(ImVec2(kThumbSize, kThumbSize));
        }
        drawList->AddRect(a, b, theme::kCardBorder);
    }

    const ImGuiStyle& style    = ImGui::GetStyle();
    const bool        isDlItem = entry.modelId == kUnknownModelId;
    const int32_t     modelId  = EffectiveModelId(entry);

    // ---------- Baris Model ID (+ input manual untuk 0.3.DL) + kategori ----------
    {
        const char* category      = CategoryName(entry.category);
        const float categoryWidth = ImGui::CalcTextSize(category).x;

        ImGui::AlignTextToFramePadding();
        if (isDlItem)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kAccent);
            ImGui::TextUnformatted("ID:");
            ImGui::PopStyleColor();
            ImGui::SameLine();

            const float inputWidth =
                std::max(56.0f, ImGui::GetContentRegionAvail().x - categoryWidth - style.ItemSpacing.x);
            ImGui::SetNextItemWidth(inputWidth);

            int value = modelId;
            if (ImGui::InputInt("##manualModelId", &value, 0, 0))
            {
                if (value == kUnknownModelId)
                    manualModelIds_.erase(ManualKey(entry));
                else
                    manualModelIds_[ManualKey(entry)] = static_cast<int32_t>(value);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Model ID custom 0.3.DL (dari artconfig server, mis. -2000).\n"
                                  "Isi sebelum Apply / Copy. -1 = belum diisi.");
        }
        else
        {
            ImGui::PushStyleColor(ImGuiCol_Text, theme::kAccent);
            ImGui::TextUnformatted(card.idLabel.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::SameLine();
        const float rightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - categoryWidth;
        if (rightX > ImGui::GetCursorPosX())
            ImGui::SetCursorPosX(rightX);
        ImGui::TextDisabled("%s", category);
        if (!entry.source.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("Server: %s", entry.source.c_str());
    }

    ImGui::TextUnformatted(card.txdLabel.c_str());
    if (card.txdTruncated && ImGui::IsItemHovered())
        ImGui::SetTooltip("TXD: %s", entry.txdName.c_str());

    ImGui::TextUnformatted(card.texLabel.c_str());
    if (card.texTruncated && ImGui::IsItemHovered())
        ImGui::SetTooltip("Texture: %s", entry.textureName.c_str());

    // ---------- Tombol ----------
    const float half = (inner - style.ItemSpacing.x) * 0.5f;
    if (ImGui::Button("Copy PAWN", ImVec2(half, 0.0f)))
        OnCopyPawn(entry);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", BuildPawnSnippet(WithEffectiveModelId(entry)).c_str());

    ImGui::SameLine();
    const bool isDemo       = snapshot_->isDemo;
    const bool unknownModel = (modelId == kUnknownModelId || modelId == 0);
    ImGui::BeginDisabled(isDemo || unknownModel);
    if (ImGui::Button("Apply", ImVec2(half, 0.0f)))
        OnApply(entry);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        const char* tip = isDemo       ? "Apply dinonaktifkan untuk data DEMO"
                        : unknownModel ? "Isi Model ID custom 0.3.DL di kolom ID terlebih dahulu"
                                       : "Kirim /edittexture langsung ke chat input SA-MP";
        ImGui::SetTooltip("%s", tip);
    }

    if (ImGui::Button("Copy Command", ImVec2(-FLT_MIN, 0.0f)))
        OnCopyCommand(entry);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", BuildEditTextureCommand(WithEffectiveModelId(entry)).c_str());

    ImGui::EndChild();

    // Outline hover pada kartu
    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseHoveringRect(rectMin, rectMax))
        ImGui::GetWindowDrawList()->AddRect(rectMin, rectMax, theme::kAccent, ImGui::GetStyle().ChildRounding, 0, 1.5f);

    ImGui::PopID();
}

void TextureBrowser::DrawFooter()
{
    const int count = static_cast<int>(filtered_.size());
    const int per   = PerPage();
    const int first = count == 0 ? 0 : page_ * per + 1;
    const int last  = std::min(count, (page_ + 1) * per);
    const int total = snapshot_ ? static_cast<int>(snapshot_->entries.size()) : 0;

    ImGui::AlignTextToFramePadding();
    ImGui::Text("Showing %d to %d of %d entries", first, last, count);
    if (count != total)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("(filtered from %d total entries)", total);
    }

    ImGui::SameLine();
    DrawPagination();
}

void TextureBrowser::DrawPagination()
{
    const int totalPages = TotalPages();
    const ImGuiStyle& style = ImGui::GetStyle();

    // Halaman yang ditampilkan: 1, (cur-2 .. cur+2), Last. Celah diisi "...".
    int pages[8];
    int pageCount = 0;
    auto push = [&](int p) {
        if (p < 0 || p >= totalPages)
            return;
        for (int k = 0; k < pageCount; ++k)
            if (pages[k] == p)
                return;
        pages[pageCount++] = p;
    };
    push(0);
    for (int p = page_ - 2; p <= page_ + 2; ++p)
        push(p);
    push(totalPages - 1);
    std::sort(pages, pages + pageCount);

    char labels[8][32];
    for (int k = 0; k < pageCount; ++k)
        std::snprintf(labels[k], sizeof(labels[k]), "%d##page%d", pages[k] + 1, pages[k]);

    // Ukur lebar total agar pagination rata kanan.
    auto buttonWidth = [&](const char* label) {
        return ImGui::CalcTextSize(label, nullptr, true).x + style.FramePadding.x * 2.0f;
    };
    float width = buttonWidth("<") + buttonWidth(">") + buttonWidth("Last");
    int   items = 3;
    for (int k = 0; k < pageCount; ++k)
    {
        width += buttonWidth(labels[k]);
        ++items;
        if (k > 0 && pages[k] - pages[k - 1] > 1)
        {
            width += ImGui::CalcTextSize("...").x;
            ++items;
        }
    }
    width += style.ItemSpacing.x * static_cast<float>(items - 1);

    const float rightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - width;
    if (rightX > ImGui::GetCursorPosX())
        ImGui::SetCursorPosX(rightX);

    int target = page_;

    ImGui::BeginDisabled(page_ <= 0);
    if (ImGui::Button("<"))
        target = page_ - 1;
    ImGui::EndDisabled();

    for (int k = 0; k < pageCount; ++k)
    {
        ImGui::SameLine();
        if (k > 0 && pages[k] - pages[k - 1] > 1)
        {
            ImGui::TextDisabled("...");
            ImGui::SameLine();
        }

        const bool current = pages[k] == page_;
        if (current)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, theme::kAccent);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::kAccentHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme::kAccentActive);
        }
        if (ImGui::Button(labels[k]))
            target = pages[k];
        if (current)
            ImGui::PopStyleColor(3);
    }

    ImGui::SameLine();
    ImGui::BeginDisabled(page_ >= totalPages - 1);
    if (ImGui::Button(">"))
        target = page_ + 1;
    ImGui::SameLine();
    if (ImGui::Button("Last"))
        target = totalPages - 1;
    ImGui::EndDisabled();

    target = std::clamp(target, 0, totalPages - 1);
    if (target != page_)
    {
        page_           = target;
        pageCacheDirty_ = true;
        scrollToTop_    = true;
    }
}

void TextureBrowser::ShowToast(std::string message, bool isError, double seconds)
{
    toastMessage_ = std::move(message);
    toastError_   = isError;
    toastUntil_   = ImGui::GetTime() + seconds;
}

void TextureBrowser::DrawToast()
{
    if (toastMessage_.empty() || ImGui::GetTime() > toastUntil_)
        return;

    ImDrawList* drawList = ImGui::GetForegroundDrawList();

    // Sudut kanan bawah panel (di atas footer pagination).
    const ImVec2 padding(14.0f, 9.0f);
    const ImVec2 textSize = ImGui::CalcTextSize(toastMessage_.c_str());
    const float  margin   = 16.0f;
    const float  footer   = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y;

    ImVec2 b(panelPos_.x + panelSize_.x - margin, panelPos_.y + panelSize_.y - footer - margin);
    ImVec2 a(b.x - textSize.x - padding.x * 2.0f, b.y - textSize.y - padding.y * 2.0f);
    if (panelSize_.x <= 0.0f || a.x < panelPos_.x)
    {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        a = ImVec2(viewport->Pos.x + (viewport->Size.x - textSize.x) * 0.5f - padding.x,
                   viewport->Pos.y + viewport->Size.y - 80.0f - textSize.y - padding.y * 2.0f);
        b = ImVec2(a.x + textSize.x + padding.x * 2.0f, a.y + textSize.y + padding.y * 2.0f);
    }

    const ImU32 accent = toastError_ ? theme::kError : theme::kSuccess;
    drawList->AddRectFilled(a, b, toastError_ ? theme::kToastBg : IM_COL32(28, 92, 56, 240), 6.0f);
    drawList->AddRect(a, b, accent, 6.0f, 0, 1.5f);
    drawList->AddText(ImVec2(a.x + padding.x, a.y + padding.y), IM_COL32(255, 255, 255, 255), toastMessage_.c_str());
}

uint64_t TextureBrowser::ManualKey(const TextureEntry& entry)
{
    return Fnv1a64(ToLowerAscii(entry.source), entry.dedupeKey);
}

int32_t TextureBrowser::EffectiveModelId(const TextureEntry& entry) const
{
    if (entry.modelId != kUnknownModelId)
        return entry.modelId;
    const auto it = manualModelIds_.find(ManualKey(entry));
    return it != manualModelIds_.end() ? it->second : kUnknownModelId;
}

TextureEntry TextureBrowser::WithEffectiveModelId(const TextureEntry& entry) const
{
    TextureEntry copy = entry;
    copy.modelId = EffectiveModelId(entry);
    return copy;
}

void TextureBrowser::OnCopyPawn(const TextureEntry& entry)
{
    const TextureEntry effective = WithEffectiveModelId(entry);
    const std::string  text      = BuildPawnSnippet(effective);
    ImGui::SetClipboardText(text.c_str());
    ShowToast(effective.modelId == kUnknownModelId ? "Copied to clipboard! (Model ID masih -1)" : "Copied to clipboard!",
              false, 2.0);
}

void TextureBrowser::OnCopyCommand(const TextureEntry& entry)
{
    const TextureEntry effective = WithEffectiveModelId(entry);
    const std::string  text      = BuildEditTextureCommand(effective);
    ImGui::SetClipboardText(text.c_str());
    ShowToast(effective.modelId == kUnknownModelId ? "Copied to clipboard! (Model ID masih -1)" : "Copied to clipboard!",
              false, 2.0);
}

void TextureBrowser::OnApply(const TextureEntry& entry)
{
    const TextureEntry effective = WithEffectiveModelId(entry);
    if (effective.modelId == kUnknownModelId || effective.modelId == 0)
    {
        ShowToast("Isi Model ID terlebih dahulu", true, 2.5);
        return;
    }

    const std::string command = BuildEditTextureCommand(effective);
    std::string error;
    if (SampBridge::SendCommand(command, &error))
    {
        ShowToast("Terkirim: " + command, false, 2.0);
        return;
    }

    ImGui::SetClipboardText(command.c_str());
    ShowToast("Apply gagal (" + error + "). Command disalin ke clipboard.", true, 3.5);
}

} // namespace satf
