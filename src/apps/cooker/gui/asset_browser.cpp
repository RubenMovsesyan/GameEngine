#include <apps/cooker/gui/asset_browser.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <system_error>

namespace cooker::gui {

bool isSourceImage(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return std::tolower(c); });
    constexpr std::array<std::string_view, 5> kExtensions = {".png", ".jpg", ".jpeg", ".tga", ".bmp"};
    return std::ranges::find(kExtensions, extension) != kExtensions.end();
}

std::size_t AssetBrowser::scan(const std::filesystem::path& root) {
    m_root = root;
    m_files.clear();
    m_selected.reset();
    m_truncated = false;

    std::error_code error;
    const auto options = std::filesystem::directory_options::skip_permission_denied;
    for (auto it = std::filesystem::recursive_directory_iterator(root, options, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
        // Hidden directories (.git, .build, ...) hold no sources and can be huge.
        if (it->is_directory(error) && it->path().filename().string().starts_with(".")) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(error) && isSourceImage(it->path())) {
            if (m_files.size() == kMaxFiles) {
                m_truncated = true;
                break;
            }
            m_files.push_back(std::filesystem::relative(it->path(), root, error));
        }
    }
    std::ranges::sort(m_files);
    return m_files.size();
}

bool AssetBrowser::draw(const Rect& rect) {
    bool changed = false;
    if (beginPanel("Assets", rect)) {
        ImGui::TextDisabled("%s", m_root.string().c_str());
        ImGui::Text("%zu image%s%s", m_files.size(), m_files.size() == 1 ? "" : "s", m_truncated ? " (truncated)" : "");
        ImGui::Separator();
        if (ImGui::BeginChild("files")) {
            for (std::size_t i = 0; i < m_files.size(); ++i) {
                const std::string label = m_files[i].string();
                if (ImGui::Selectable(label.c_str(), m_selected == i)) {
                    changed = m_selected != i;
                    m_selected = i;
                }
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
    return changed;
}

std::optional<std::filesystem::path> AssetBrowser::selected() const {
    if (!m_selected) {
        return std::nullopt;
    }
    return m_files[*m_selected];
}

} // namespace cooker::gui
