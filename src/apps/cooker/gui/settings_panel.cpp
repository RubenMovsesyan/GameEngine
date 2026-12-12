#include <apps/cooker/gui/settings_panel.hpp>

#include <cstring>
#include <span>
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

SettingsPanel::Action SettingsPanel::draw(const Rect& rect, cook::CookSettings& settings, std::filesystem::path& out, const Status& status) {
    Action action = Action::None;
    if (out != m_out_shown) {
        const std::string text = out.string();
        const std::size_t length = std::min(text.size(), m_out_buffer.size() - 1);
        std::memcpy(m_out_buffer.data(), text.data(), length);
        m_out_buffer[length] = '\0';
        m_out_shown = out;
    }

    if (beginPanel("Settings", rect)) {
        ImGui::BeginDisabled(status.busy);
        enumCombo("format", settings.format, cook::kTextureFormatNames);
        enumCombo("quality", settings.quality, cook::kCookQualityNames);
        enumCombo("color", settings.color_space, cook::kColorSpaceNames);
        enumCombo("encoder", settings.encoder, cook::kEncoderNames);
        ImGui::EndDisabled();
        if (!status.invalid.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "%s", status.invalid.c_str());
            ImGui::PopTextWrapPos();
        }

        ImGui::Spacing();
        ImGui::TextUnformatted("output folder");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##out", m_out_buffer.data(), m_out_buffer.size());
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            out = std::filesystem::absolute(m_out_buffer.data());
            m_out_shown.clear(); // re-shown absolute next frame
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", out.string().c_str());
        }

        ImGui::Spacing();
        const bool can_cook = !status.busy && status.invalid.empty();
        ImGui::BeginDisabled(!can_cook || !status.has_selection);
        if (ImGui::Button("Cook", {-1.0f, 0.0f})) {
            action = Action::Cook;
        }
        ImGui::EndDisabled();
        if (status.progress) {
            const auto [done, total] = *status.progress;
            const float fraction = total == 0 ? 1.0f : static_cast<float>(done) / static_cast<float>(total);
            const std::string label = std::to_string(done) + " / " + std::to_string(total);
            ImGui::ProgressBar(fraction, {-1.0f, 0.0f}, label.c_str());
            if (ImGui::Button("Cancel", {-1.0f, 0.0f})) {
                action = Action::Cancel;
            }
        } else {
            ImGui::BeginDisabled(!can_cook);
            if (ImGui::Button("Cook all", {-1.0f, 0.0f})) {
                action = Action::CookAll;
            }
            ImGui::EndDisabled();
        }

        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Cook writes the selected image to <output>/<path>@<color>.ktx2 and shows it on the right; Cook all "
                            "does every image in the list. Same as ./run cooker --cook <dir>.");
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    return action;
}

} // namespace cooker::gui
