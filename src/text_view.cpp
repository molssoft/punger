#include "text_view.h"

#include <algorithm>
#include <ostream>

TextView::TextView(Terminal& terminal, std::string heading, const std::string& text)
    : View(terminal), heading_(std::move(heading)) {
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        lines_.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    while (lines_.size() > 1 && lines_.back().empty()) lines_.pop_back();
}

void TextView::onShow() {
    std::ostream& out = terminal().out();
    std::size_t top = 0;
    bool firstPass = true;

    while (true) {
        if (!firstPass) resetScreen();
        firstPass = false;

        const std::size_t width = static_cast<std::size_t>(std::max(terminal().width() - 1, 10));
        const std::size_t height = static_cast<std::size_t>(std::max(terminal().height(), 4));
        // App bar, heading and a spare line so the screen never scrolls.
        const std::size_t visible = std::max<std::size_t>(height - 3, 1);
        const std::size_t maxTop = lines_.size() > visible ? lines_.size() - visible : 0;
        top = std::min(top, maxTop);

        out << "\x1b[?25l";
        if (!heading_.empty()) out << heading_.substr(0, width) << '\n';

        bool resized = false;
        bool draw = true;
        while (!resized) {
            if (draw) {
                // Redraw the page in place: back to the first text row, clear and write each line.
                out << "\x1b[" << (heading_.empty() ? 2 : 3) << ";1H";
                for (std::size_t i = 0; i < visible; ++i) {
                    out << "\x1b[2K";
                    if (top + i < lines_.size()) out << lines_[top + i].substr(0, width);
                    out << '\n';
                }
                out.flush();
            }
            draw = true;
            switch (terminal().readKey()) {
                case Key::Up: top = top > 0 ? top - 1 : 0; break;
                case Key::Down: top = std::min(top + 1, maxTop); break;
                case Key::PageUp: top = top > visible ? top - visible : 0; break;
                case Key::PageDown: top = std::min(top + visible, maxTop); break;
                case Key::Home: top = 0; break;
                case Key::End: top = maxTop; break;
                case Key::Escape:
                case Key::Eof:
                case Key::Backspace:
                    out << "\x1b[?25h";
                    return;
                case Key::Resize: resized = true; break;
                default: draw = false; break;
            }
        }
    }
}
