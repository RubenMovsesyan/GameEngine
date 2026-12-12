#pragma once

#include <apps/cooker/gui/layout.hpp>

#include <cstddef>
#include <deque>
#include <string>

namespace cooker::gui {

// The bottom panel: the cooker's own messages, newest last, scrolled to the end when new ones
// arrive. Keeps the last kMaxLines.
//
// Engine log lines (RLOG) don't appear here: rlog writes to stdout and has no sink to hook.
// Frame thread only.
class LogPanel {
    public:
        enum class Level {
            Info,
            Warning,
            Error,
        };

        static constexpr std::size_t kMaxLines = 1000;

        [[gnu::format(printf, 3, 4)]] void add(Level level, const char* format, ...);

        void draw(const Rect& rect);

    private:
        struct Line {
                Level level;
                std::string text;
        };
        std::deque<Line> m_lines;
        bool m_scroll_to_end = false;
};

} // namespace cooker::gui
