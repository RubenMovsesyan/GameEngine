#include <apps/cooker/gui/preview_panel.hpp>

#include <sokol_app.h>
#include <sokol_gfx.h>
#include <sokol_imgui.h>

#include <algorithm>
#include <array>

namespace cooker::gui {

namespace {

gpu::SamplerHandle makeSampler(sg_filter filter, const char* label) {
    sg_sampler_desc desc = {};
    desc.min_filter = SG_FILTER_LINEAR; // minifying always blends, through the mips
    desc.mag_filter = filter;
    desc.mipmap_filter = SG_FILTER_LINEAR;
    desc.wrap_u = SG_WRAP_CLAMP_TO_EDGE;
    desc.wrap_v = SG_WRAP_CLAMP_TO_EDGE;
    desc.label = label;
    return gpu::makeSampler(desc);
}

constexpr std::array<const char*, 5> kZoomNames = {"fit", "1x", "2x", "4x", "8x"};

} // namespace

PreviewPanel::PreviewPanel()
    : m_linear(makeSampler(SG_FILTER_LINEAR, "cooker preview linear")), m_nearest(makeSampler(SG_FILTER_NEAREST, "cooker preview nearest")) {}

void PreviewPanel::drawPane(const char* id, const Pane& pane, ImVec2 size, bool leader) {
    const bool fixed_zoom = m_zoom != Zoom::Fit;
    if (!leader && fixed_zoom) {
        ImGui::SetNextWindowScroll(m_scroll);
    }
    const float info_height = ImGui::GetTextLineHeightWithSpacing();
    ImGui::BeginGroup();
    if (ImGui::BeginChild(id, {size.x, std::max(size.y - info_height, 1.0f)}, ImGuiChildFlags_Borders, fixed_zoom ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_NoScrollbar)) {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        if (pane.texture && pane.texture->width() > 0) {
            const float w = static_cast<float>(pane.texture->width());
            const float h = static_cast<float>(pane.texture->height());
            float scale = 1.0f;
            if (fixed_zoom) {
                // One texel per physical pixel at 1x.
                const float pixels_per_unit = std::max(ImGui::GetIO().DisplayFramebufferScale.x, 1.0f);
                scale = static_cast<float>(1 << (static_cast<int>(m_zoom) - 1)) / pixels_per_unit;
            } else {
                scale = std::min(avail.x / w, avail.y / h);
            }
            const ImVec2 image = {w * scale, h * scale};
            if (!fixed_zoom) { // centred
                ImGui::SetCursorPos({ImGui::GetCursorPosX() + (avail.x - image.x) * 0.5f, ImGui::GetCursorPosY() + (avail.y - image.y) * 0.5f});
            }
            const sg_sampler sampler = *(fixed_zoom ? m_nearest : m_linear);
            ImGui::Image(simgui_imtextureid_with_sampler(pane.texture->view(), sampler), image);
            if (leader && fixed_zoom) {
                m_scroll = {ImGui::GetScrollX(), ImGui::GetScrollY()};
            }
        } else {
            const ImVec2 text = ImGui::CalcTextSize(pane.empty.c_str(), nullptr, false, avail.x);
            ImGui::SetCursorPos({std::max((avail.x - text.x) * 0.5f, 0.0f), std::max((avail.y - text.y) * 0.5f, 0.0f)});
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + avail.x);
            ImGui::TextDisabled("%s", pane.empty.c_str());
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::EndChild();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x);
    ImGui::TextUnformatted(pane.info.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
}

void PreviewPanel::draw(const Rect& rect, const std::optional<std::filesystem::path>& selected) {
    // No background: the preview renderer's image shows through behind the two frames.
    if (beginPanel("Preview", rect, ImGuiWindowFlags_NoBackground)) {
        ImGui::SetNextItemWidth(ImGui::CalcTextSize("fitxx").x + ImGui::GetFrameHeight() * 2.0f);
        if (ImGui::BeginCombo("zoom", kZoomNames[static_cast<std::size_t>(m_zoom)])) {
            for (std::size_t i = 0; i < kZoomNames.size(); ++i) {
                if (ImGui::Selectable(kZoomNames[i], i == static_cast<std::size_t>(m_zoom))) {
                    m_zoom = static_cast<Zoom>(i);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (selected) {
            ImGui::TextUnformatted(selected->string().c_str());
        } else {
            ImGui::TextDisabled("select an image on the left");
        }

        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const ImVec2 half = {std::max((avail.x - spacing) * 0.5f, 1.0f), std::max(avail.y, 1.0f)};
        drawPane("source", m_source, half, true);
        ImGui::SameLine();
        drawPane("cooked", m_cooked, half, false);
    }
    ImGui::End();
}

} // namespace cooker::gui
