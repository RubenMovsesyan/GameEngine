#include <apps/cooker/gui/folder_picker.hpp>

#include <imgui.h>

#include <algorithm>
#include <cstring>
#include <system_error>

namespace cooker::gui {

namespace {
constexpr const char* kTitle = "Choose folder";
}

void FolderPicker::open(const std::filesystem::path& start) {
    std::filesystem::path dir = start.empty() ? std::filesystem::current_path() : std::filesystem::absolute(start);
    std::error_code error;
    while (!std::filesystem::is_directory(dir, error) && dir.has_parent_path() && dir.parent_path() != dir) {
        dir = dir.parent_path();
    }
    navigate(dir);
    m_open_requested = true;
}

void FolderPicker::navigate(const std::filesystem::path& dir) {
    m_dir = dir.lexically_normal();
    if (m_dir.has_relative_path() && !m_dir.has_filename()) {
        m_dir = m_dir.parent_path(); // "/a/b/" -> "/a/b"
    }
    m_subdirs.clear();
    m_error.clear();
    std::error_code error;
    for (auto it = std::filesystem::directory_iterator(m_dir, std::filesystem::directory_options::skip_permission_denied, error);
         !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
        std::error_code entry_error;
        if (it->is_directory(entry_error)) {
            std::string name = it->path().filename().string();
            if (m_show_hidden || !name.starts_with(".")) {
                m_subdirs.push_back(std::move(name));
            }
        }
    }
    if (error) {
        m_error = error.message();
    }
    std::ranges::sort(m_subdirs);
    const std::string text = m_dir.string();
    const std::size_t length = std::min(text.size(), m_path_buffer.size() - 1);
    std::memcpy(m_path_buffer.data(), text.data(), length);
    m_path_buffer[length] = '\0';
}

std::optional<std::filesystem::path> FolderPicker::draw() {
    if (m_open_requested) {
        ImGui::OpenPopup(kTitle);
        m_open_requested = false;
    }
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Appearing, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(700.0f, display.x * 0.9f), std::min(500.0f, display.y * 0.9f)}, ImGuiCond_Appearing);

    std::optional<std::filesystem::path> chosen;
    if (!ImGui::BeginPopupModal(kTitle)) {
        return chosen;
    }
    std::optional<std::filesystem::path> next;
    if (ImGui::Button("Up") && m_dir.has_parent_path()) {
        next = m_dir.parent_path();
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("hidden", &m_show_hidden)) {
        next = m_dir;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputText("##path", m_path_buffer.data(), m_path_buffer.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
        std::error_code error;
        const std::filesystem::path typed = m_path_buffer.data();
        if (std::filesystem::is_directory(typed, error)) {
            next = std::filesystem::absolute(typed);
        } else {
            m_error = "not a directory: " + typed.string();
        }
    }
    if (!m_error.empty()) {
        ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "%s", m_error.c_str());
    }

    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("dirs", {0, -footer}, ImGuiChildFlags_Borders)) {
        if (m_subdirs.empty()) {
            ImGui::TextDisabled("no subfolders");
        }
        for (const std::string& name : m_subdirs) {
            if (ImGui::Selectable((name + "/").c_str())) {
                next = m_dir / name;
            }
        }
    }
    ImGui::EndChild();

    if (ImGui::Button("Open")) {
        chosen = m_dir;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("Open browses %s", m_dir.filename().empty() ? m_dir.string().c_str() : m_dir.filename().string().c_str());
    ImGui::EndPopup();

    if (next) {
        navigate(*next);
    }
    return chosen;
}

} // namespace cooker::gui
