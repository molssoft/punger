#include "menu_view.h"

#include <ostream>
#include <string>

namespace {
constexpr const char* kHideCursor = "\x1b[?25l";
constexpr const char* kShowCursor = "\x1b[?25h";
constexpr const char* kClearLine = "\x1b[2K\r";
constexpr const char* kInverse = "\x1b[7m";
constexpr const char* kReset = "\x1b[0m";
}  // namespace

void MenuView::draw(std::size_t selected, bool redraw) const {
    std::ostream& out = terminal().out();
    const auto& items = menu_.items();
    if (redraw) out << "\x1b[" << (items.size() + 1) << 'A';  // back to the title line

    // Title centred in a full-width bar of '='.
    const std::string label = " " + menu_.title() + " ";
    const int total = terminal().width();
    const int fill = total > static_cast<int>(label.size()) ? total - static_cast<int>(label.size()) : 0;
    const int left = fill / 2;
    out << kClearLine << std::string(left, '=') << label << std::string(fill - left, '=') << '\n';
    for (std::size_t i = 0; i < items.size(); ++i) {
        out << kClearLine;
        if (i == selected) {
            out << kInverse << " > " << items[i].label << ' ' << kReset << '\n';
        } else {
            out << "   " << items[i].label << '\n';
        }
    }
    out.flush();
}

void MenuView::onShow() {
    std::ostream& out = terminal().out();
    const auto& items = menu_.items();
    if (items.empty()) return;

    std::size_t selected = 0;
    while (true) {
        out << kHideCursor;
        draw(selected, false);

        // Navigate until Enter (act) or Escape / end of input (close).
        bool acted = false;
        while (!acted) {
            switch (terminal().readKey()) {
                case Key::Up:
                    selected = (selected + items.size() - 1) % items.size();
                    draw(selected, true);
                    break;
                case Key::Down:
                    selected = (selected + 1) % items.size();
                    draw(selected, true);
                    break;
                case Key::Enter:
                    acted = true;
                    break;
                case Key::Escape:
                    if (escapeCloses_) {
                        out << kShowCursor;
                        return;
                    }
                    break;
                case Key::Eof:
                    out << kShowCursor;
                    return;
                case Key::Other:
                    break;
            }
        }

        out << kShowCursor;
        const MenuItem& item = items[selected];
        if (item.exits) return;
        if (item.action) item.action();

        terminal().clear();  // back on this menu after the action: start from the top again
    }
}
