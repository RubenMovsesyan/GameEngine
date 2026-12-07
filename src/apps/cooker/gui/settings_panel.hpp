#pragma once

#include <apps/cooker/cook_settings.hpp>
#include <apps/cooker/gui/layout.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>

namespace cooker::gui {

// The right panel: the cook settings (one set, used for every cook), the output folder, and
// the buttons. Draws what the Cooker tells it and reports what was pressed.
class SettingsPanel {
    public:
        enum class Action {
            None,
            Cook,    // the selected image
            CookAll, // every image under the root
            Cancel,  // a running Cook all
        };

        struct Status {
                bool has_selection = false;
                bool busy = false; // a cook (one or all) is running: no new one
                // Cook all's progress while it runs: files done, files in all.
                std::optional<std::pair<std::size_t, std::size_t>> progress;
                // Why these settings can't cook (BC5 + sRGB); empty when they can.
                std::string invalid;
        };

        // Edits `settings` and `out` (the folder cooked files go to) in place.
        Action draw(const Rect& rect, CookSettings& settings, std::filesystem::path& out, const Status& status);

    private:
        std::array<char, 1024> m_out_buffer{};
        std::filesystem::path m_out_shown; // what m_out_buffer was filled from
};

} // namespace cooker::gui
