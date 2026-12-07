#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace cooker::gui {

// A modal "Choose folder" dialog drawn with ImGui (sokol_app has no native file dialog):
// a path you can type into, Up, the subdirectories to click into, Open and Cancel.
class FolderPicker {
    public:
        // Opens the dialog at `start` (its nearest existing parent).
        void open(const std::filesystem::path& start);

        // Call every frame inside the ImGui frame. Returns the chosen folder the frame Open is
        // pressed; nullopt otherwise (closed, cancelled, still choosing).
        std::optional<std::filesystem::path> draw();

    private:
        void navigate(const std::filesystem::path& dir);

        std::filesystem::path m_dir;
        std::vector<std::string> m_subdirs;
        std::string m_error;
        std::array<char, 1024> m_path_buffer{};
        bool m_open_requested = false;
        bool m_show_hidden = false;
};

} // namespace cooker::gui
