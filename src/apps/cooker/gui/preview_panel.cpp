#include <apps/cooker/gui/preview_panel.hpp>

#include <algorithm>
#include <string>

namespace cooker::gui {

namespace {

// One framed half of the preview, with its label centred inside.
void placeholder(const char* id, const char* label, ImVec2 size) {
    if (ImGui::BeginChild(id, size, ImGuiChildFlags_Borders)) {
        const ImVec2 text = ImGui::CalcTextSize(label);
        ImGui::SetCursorPos({(size.x - text.x) * 0.5f, (size.y - text.y) * 0.5f});
        ImGui::TextDisabled("%s", label);
    }
    ImGui::EndChild();
}

} // namespace

void PreviewPanel::draw(const Rect& rect, const std::optional<std::filesystem::path>& selected) {
    // No background: the preview renderer's image shows through behind the two frames.
    if (beginPanel("Preview", rect, ImGuiWindowFlags_NoBackground)) {
        if (selected) {
            ImGui::Text("%s", selected->string().c_str());
        } else {
            ImGui::TextDisabled("select an image on the left");
        }

        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float line = ImGui::GetTextLineHeightWithSpacing();
        const ImVec2 half = {(avail.x - spacing) * 0.5f, std::max(avail.y - line, 1.0f)};
        placeholder("source", "source", half);
        ImGui::SameLine();
        placeholder("cooked", "cooked (not cooked yet)", half);
        ImGui::TextDisabled("difference: --");
    }
    ImGui::End();
}

} // namespace cooker::gui
