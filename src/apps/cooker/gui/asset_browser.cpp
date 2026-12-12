#include <apps/cooker/gui/asset_browser.hpp>

#include <algorithm>
#include <string>

namespace cooker::gui {

void AssetBrowser::setScanning(const std::filesystem::path& root) {
    m_root = root;
    m_files.clear();
    m_selected.reset();
    m_scanning = true;
    m_truncated = false;
}

void AssetBrowser::setFiles(std::vector<std::filesystem::path> files) {
    m_files = std::move(files);
    m_truncated = m_files.size() > kMaxFiles;
    if (m_truncated) {
        m_files.resize(kMaxFiles);
    }
    m_selected.reset();
    m_scanning = false;
}

AssetBrowser::Events AssetBrowser::draw(const Rect& rect, float max_width) {
    Events events;
    // Resizable from its right edge only: the constraints pin the height to the layout's, and
    // the position is set every frame. The size is only set when it first appears, so a drag
    // sticks; Layout reads width() back next frame.
    ImGui::SetNextWindowPos({rect.x, rect.y});
    ImGui::SetNextWindowSize({rect.w, rect.h}, ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints({kMinBrowser, rect.h}, {max_width, rect.h});
    if (ImGui::Begin("Assets", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus)) {
        events.choose_folder = ImGui::Button("Folder...");
        ImGui::SameLine();
        events.rescan = ImGui::Button("Rescan");
        ImGui::TextDisabled("%s", m_root.string().c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", m_root.string().c_str());
        }
        if (m_scanning) {
            ImGui::TextUnformatted("scanning...");
        } else {
            ImGui::Text("%zu image%s%s", m_files.size(), m_files.size() == 1 ? "" : "s", m_truncated ? " (truncated)" : "");
        }
        ImGui::Separator();
        if (ImGui::BeginChild("files", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
            for (std::size_t i = 0; i < m_files.size(); ++i) {
                const std::string label = m_files[i].string();
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(label.c_str(), m_selected == i)) {
                    events.selection_changed = m_selected != i;
                    m_selected = i;
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                    ImGui::SetTooltip("%s", (m_root / m_files[i]).string().c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    m_width = ImGui::GetWindowWidth();
    ImGui::End();
    return events;
}

bool AssetBrowser::select(const std::filesystem::path& relative) {
    const auto it = std::ranges::find(m_files, relative.lexically_normal());
    if (it == m_files.end()) {
        return false;
    }
    m_selected = static_cast<std::size_t>(it - m_files.begin());
    return true;
}

std::optional<std::filesystem::path> AssetBrowser::selected() const {
    if (!m_selected) {
        return std::nullopt;
    }
    return m_files[*m_selected];
}

} // namespace cooker::gui
