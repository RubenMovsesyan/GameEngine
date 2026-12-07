#pragma once

#include <apps/cooker/cook_settings.hpp>
#include <apps/cooker/gui/layout.hpp>

#include <filesystem>
#include <optional>

namespace cooker::gui {

// The right panel: the cook settings for the selected texture, and the Cook button. The
// controls edit `settings` but are disabled until cooking exists; draw() never reports a
// cook request yet.
class SettingsPanel {
    public:
        // Returns true when Cook was pressed (never, for now).
        bool draw(const Rect& rect, const std::optional<std::filesystem::path>& selected, CookSettings& settings);
};

} // namespace cooker::gui
