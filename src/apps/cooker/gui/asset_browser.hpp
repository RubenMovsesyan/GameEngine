#pragma once

#include <apps/cooker/gui/layout.hpp>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <vector>

namespace cooker::gui {

// The left panel: every source image under the root directory (recursively), as paths
// relative to it. Clicking one selects it; hovering shows its full path. Its right edge drags
// to resize it. The listing itself (cook::listSourceImages) runs on a background job in the
// Cooker; this only shows it.
class AssetBrowser {
    public:
        static constexpr std::size_t kMaxFiles = 10000;

        struct Events {
                bool selection_changed = false;
                bool choose_folder = false; // "Folder..." pressed
                bool rescan = false;        // "Rescan" pressed
        };

        // A new root whose listing is under way: clears the list and the selection.
        void setScanning(const std::filesystem::path& root);
        // The listing for the current root (at most kMaxFiles + 1: the extra one means truncated).
        void setFiles(std::vector<std::filesystem::path> files);

        // Selects `relative` if it's in the list (as if clicked, without reporting it). Returns
        // whether it was.
        bool select(const std::filesystem::path& relative);

        // `max_width`: how wide the user may drag it (gui::maxBrowserWidth).
        Events draw(const Rect& rect, float max_width);

        // The selected file, relative to the root; nullopt until one is clicked.
        std::optional<std::filesystem::path> selected() const;
        const std::filesystem::path& root() const { return m_root; }
        // The width the user dragged it to; 0 until the first draw.
        float width() const { return m_width; }

    private:
        std::filesystem::path m_root;
        std::vector<std::filesystem::path> m_files;
        std::optional<std::size_t> m_selected;
        bool m_scanning = false;
        bool m_truncated = false;
        float m_width = 0.0f;
};

} // namespace cooker::gui
