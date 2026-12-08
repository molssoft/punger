#include "menu_screen.h"

#include <ostream>
#include <string>

namespace {
constexpr const char* kHideCursor = "\x1b[?25l";
constexpr const char* kShowCursor = "\x1b[?25h";
constexpr const char* kClearLine = "\x1b[2K\r";
constexpr const char* kInverse = "\x1b[7m";
constexpr const char* kReset = "\x1b[0m";
}  // namespace

void MenuScreen::draw(const Menu& menu, std::size_t selected, bool redraw) const {
    const auto& items = menu.items();
    if (redraw) out_ << "\x1b[" << (items.size() + 1) << 'A';  // back to the title line

    // Title centred in a full-width bar of '='.
    const std::string label = " " + menu.title() + " ";
    const int total = width_();
    const int fill = total > static_cast<int>(label.size()) ? total - static_cast<int>(label.size()) : 0;
    const int left = fill / 2;
    out_ << kClearLine << std::string(left, '=') << label << std::string(fill - left, '=') << '\n';
    for (std::size_t i = 0; i < items.size(); ++i) {
        out_ << kClearLine;
        if (i == selected) {
            out_ << kInverse << " > " << items[i].label << ' ' << kReset << '\n';
        } else {
            out_ << "   " << items[i].label << '\n';
        }
    }
    out_.flush();
}

void MenuScreen::clear() const {
    out_ << "\x1b[2J\x1b[H";
    out_.flush();
}

void MenuScreen::waitForKey(const std::string& prompt) const {
    out_ << '\n' << prompt << std::flush;
    readKey_();
    out_ << '\n';
}

void MenuScreen::run(const Menu& menu, bool escapeCloses) const {
    const auto& items = menu.items();
    if (items.empty()) return;

    std::size_t selected = 0;
    while (true) {
        clear();
        out_ << kHideCursor;
        draw(menu, selected, false);

        // Navigate until Enter (act) or Escape / end of input (close).
        bool acted = false;
        while (!acted) {
            switch (readKey_()) {
                case Key::Up:
                    selected = (selected + items.size() - 1) % items.size();
                    draw(menu, selected, true);
                    break;
                case Key::Down:
                    selected = (selected + 1) % items.size();
                    draw(menu, selected, true);
                    break;
                case Key::Enter:
                    acted = true;
                    break;
                case Key::Escape:
                    if (escapeCloses) {
                        out_ << kShowCursor;
                        return;
                    }
                    break;
                case Key::Eof:
                    out_ << kShowCursor;
                    return;
                case Key::Other:
                    break;
            }
        }

        out_ << kShowCursor;
        const MenuItem& item = items[selected];
        if (item.exits) return;
        if (item.action) item.action();
    }
}
