#include "menu_screen.h"

#include <iostream>
#include <string>

void MenuScreen::render(const Menu& menu) const {
    out_ << "\n=== " << menu.title() << " ===\n";
    const auto& items = menu.items();
    for (std::size_t i = 0; i < items.size(); ++i) {
        out_ << "  " << (i + 1) << ") " << items[i].label << '\n';
    }
    out_ << "  0) Exit\n";
}

std::optional<std::size_t> MenuScreen::readChoice(const Menu& menu) const {
    std::string line;
    while (true) {
        out_ << "> " << std::flush;
        if (!std::getline(in_, line)) return std::nullopt;  // end of input

        try {
            std::size_t pos = 0;
            const unsigned long n = std::stoul(line, &pos);
            if (pos == line.size()) {
                if (n == 0) return std::nullopt;
                if (n <= menu.items().size()) return static_cast<std::size_t>(n - 1);
            }
        } catch (const std::exception&) {
            // fall through to the error message
        }
        out_ << "Invalid choice.\n";
    }
}

void MenuScreen::run(const Menu& menu) const {
    while (true) {
        render(menu);
        const auto choice = readChoice(menu);
        if (!choice) return;
        if (const auto& action = menu.items()[*choice].action) action();
    }
}
