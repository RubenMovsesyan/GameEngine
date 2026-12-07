#include <apps/cooker/gui/settings_panel.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace cooker::gui {

namespace {

// A combo over `names` editing an enum whose values are 0..names.size()-1.
template <typename Enum>
void enumCombo(const char* label, Enum& value, std::span<const std::string_view> names) {
    const auto index = static_cast<std::size_t>(value);
    const std::string preview(names[index]);
    if (ImGui::BeginCombo(label, preview.c_str())) {
        for (std::size_t i = 0; i < names.size(); ++i) {
            const std::string name(names[i]);
            if (ImGui::Selectable(name.c_str(), i == index)) {
                value = static_cast<Enum>(i);
            }
        }
        ImGui::EndCombo();
    }
}

} // namespace

bool SettingsPanel::draw(const Rect& rect, const std::optional<std::filesystem::path>& selected, CookSettings& settings) {
    if (beginPanel("Settings", rect)) {
        ImGui::TextDisabled("%s", selected ? selected->filename().string().c_str() : "no image selected");
        ImGui::Separator();

        ImGui::BeginDisabled(); // until cooking exists
        enumCombo("format", settings.format, kTextureFormatNames);
        enumCombo("quality", settings.quality, kCookQualityNames);
        ImGui::Spacing();
        ImGui::Button("Cook", {-1.0f, 0.0f});
        ImGui::EndDisabled();

        ImGui::Spacing();
        ImGui::TextWrapped("Cooking isn't implemented yet: these settings are placeholders.");
    }
    ImGui::End();
    return false;
}

} // namespace cooker::gui
