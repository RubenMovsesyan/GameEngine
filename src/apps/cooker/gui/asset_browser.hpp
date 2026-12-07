#pragma once

#include <apps/cooker/gui/layout.hpp>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <vector>

namespace cooker::gui {

// The left panel: every source image under the root directory (recursively), as paths
// relative to it. Clicking one selects it. scan() runs on the frame thread, so a huge tree
// stalls a frame; it stops at kMaxFiles.
class AssetBrowser {
    public:
        static constexpr std::size_t kMaxFiles = 10000;

        // Lists the images under `root`. Returns how many it found.
        std::size_t scan(const std::filesystem::path& root);

        // Returns true when the selection changed this frame.
        bool draw(const Rect& rect);

        // The selected file, relative to the root; nullopt until one is clicked.
        std::optional<std::filesystem::path> selected() const;

        const std::filesystem::path& root() const { return m_root; }

    private:
        std::filesystem::path m_root;
        std::vector<std::filesystem::path> m_files;
        std::optional<std::size_t> m_selected;
        bool m_truncated = false;
};

// The source formats the cooker reads (the engine's image loader's extensions).
bool isSourceImage(const std::filesystem::path& path);

} // namespace cooker::gui
