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
    const bool hasTitle = !menu_.title().empty();
    if (redraw) out << "\x1b[" << (items.size() + (hasTitle ? 1 : 0)) << 'A';  // back to the first menu line

    if (hasTitle) out << kClearLine << menu_.title() << '\n';  // optional sub-heading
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
        menu_ = build_();  // the menu may have changed since the last pass
        if (items.empty()) return;
        if (selected >= items.size()) selected = items.size() - 1;

        out << kHideCursor;
        draw(selected, false);

        // Navigate until Enter (act) or Escape / end of input (close).
        bool acted = false, resized = false;
        while (!acted && !resized) {
            switch (terminal().readKey()) {
                case Key::Up:
                    if (selected > 0) --selected;
                    draw(selected, true);
                    break;
                case Key::Down:
                    if (selected + 1 < items.size()) ++selected;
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
                case Key::Resize:
                    resized = true;
                    break;
                case Key::Left:
                case Key::Right:
                case Key::Tab:
                case Key::PageUp:
                case Key::PageDown:
                case Key::Home:
                case Key::End:
                case Key::Backspace:
                case Key::I:
                case Key::Other:
                    break;
            }
        }

        if (resized) {
            resetScreen();  // new window size: draw everything again
            continue;
        }

        out << kShowCursor;
        const MenuItem& item = items[selected];
        if (item.exits) return;
        if (item.action) item.action();

        resetScreen();  // back on this menu after the action: start from the top again
    }
}
