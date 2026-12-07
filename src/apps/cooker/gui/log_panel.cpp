#include <apps/cooker/gui/log_panel.hpp>

#include <cstdarg>
#include <cstdio>

namespace cooker::gui {

void LogPanel::add(Level level, const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    m_lines.push_back({level, buffer});
    while (m_lines.size() > kMaxLines) {
        m_lines.pop_front();
    }
    m_scroll_to_end = true;
}

void LogPanel::draw(const Rect& rect) {
    if (beginPanel("Log", rect)) {
        for (const Line& line : m_lines) {
            switch (line.level) {
                case Level::Info:
                    ImGui::TextUnformatted(line.text.c_str());
                    break;
                case Level::Warning:
                    ImGui::TextColored({1.0f, 0.8f, 0.3f, 1.0f}, "%s", line.text.c_str());
                    break;
                case Level::Error:
                    ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "%s", line.text.c_str());
                    break;
            }
        }
        if (m_scroll_to_end) {
            ImGui::SetScrollHereY(1.0f);
            m_scroll_to_end = false;
        }
    }
    ImGui::End();
}

} // namespace cooker::gui
