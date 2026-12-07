#pragma once

#include <apps/cooker/gui/layout.hpp>

#include <filesystem>
#include <optional>

namespace cooker::gui {

// The centre panel: the selected texture as its source and as cooked, side by side, and the
// difference between them. Placeholders for now -- it will show the two images (engine
// textures through simgui) and an error metric once cooking exists.
class PreviewPanel {
    public:
        void draw(const Rect& rect, const std::optional<std::filesystem::path>& selected);
};

} // namespace cooker::gui
