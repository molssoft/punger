#include "table_view.h"

#include <algorithm>
#include <cwctype>
#include <ostream>

namespace {
constexpr const char* kHideCursor = "\x1b[?25l";
constexpr const char* kShowCursor = "\x1b[?25h";
constexpr const char* kClearLine = "\x1b[2K\r";
constexpr const char* kInverse = "\x1b[7m";
constexpr const char* kReset = "\x1b[0m";
constexpr const char* kGreen = "\x1b[32m";
constexpr std::size_t kGap = 3;         // spaces between columns
constexpr std::size_t kPrefix = 3;      // "   " or " > " in front of each row
constexpr std::size_t kMinCol = 4;      // columns are never squeezed below this

bool isContinuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// Number of characters on screen for a UTF-8 string.
std::size_t displayWidth(const std::string& s) {
    return static_cast<std::size_t>(std::count_if(s.begin(), s.end(), [](char c) { return !isContinuation(c); }));
}

// First `count` characters of a UTF-8 string.
std::string head(const std::string& s, std::size_t count) {
    std::size_t i = 0;
    while (i < s.size() && count > 0) {
        ++i;
        while (i < s.size() && isContinuation(s[i])) ++i;
        --count;
    }
    return s.substr(0, i);
}

// Shorten to at most `width` characters, ending in "..." when cut.
std::string truncate(const std::string& s, std::size_t width) {
    if (displayWidth(s) <= width) return s;
    if (width <= 3) return head(s, width);
    return head(s, width - 3) + "...";
}

// Last `width` characters, with "..." in front when cut (for long paths).
std::string tail(const std::string& s, std::size_t width) {
    const std::size_t w = displayWidth(s);
    if (w <= width) return s;
    if (width <= 3) return head(s, width);
    std::size_t skip = w - (width - 3);
    std::size_t i = 0;
    while (i < s.size() && skip > 0) {
        ++i;
        while (i < s.size() && isContinuation(s[i])) ++i;
        --skip;
    }
    return "..." + s.substr(i);
}

// A UTF-8 string as lower-cased code points (invalid bytes are taken as they are).
std::u32string foldCase(const std::string& s) {
    std::u32string out;
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const std::size_t len = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        char32_t cp = len == 1 ? c : c & (0xFFu >> (len + 1));
        for (std::size_t k = 1; k < len && i + k < s.size(); ++k) cp = (cp << 6) | (s[i + k] & 0x3Fu);
        out.push_back(cp < 0x10000 ? static_cast<char32_t>(std::towlower(static_cast<wint_t>(cp))) : cp);
        i += len;
    }
    return out;
}
}  // namespace

// Adds the key just pressed to the type-ahead text and moves `selected` to the first row that starts with it.
// Returns false if nothing changed (not a character, or no row matches).
bool TableView::typeAhead(std::size_t& selected) {
    const wchar_t ch = terminal().typedChar();
    if (ch == 0) return false;
    const auto now = std::chrono::steady_clock::now();
    const bool fresh = typed_.empty() || now - typedAt_ > std::chrono::seconds(1);
    std::u32string wanted = fresh ? std::u32string() : typed_;
    wanted.push_back(static_cast<char32_t>(std::towlower(static_cast<wint_t>(ch))));
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].empty()) continue;
        const std::u32string name = foldCase(rows_[i][0]);
        if (name.compare(0, wanted.size(), wanted) == 0) {
            typed_ = wanted;
            typedAt_ = now;
            selected = i;
            return true;
        }
    }
    return false;
}

TableView::TableView(Terminal& terminal, std::vector<Column> columns, std::vector<Row> rows,
                     bool escapeCloses)
    : View(terminal),
      columns_(std::move(columns)),
      rows_(std::move(rows)),
      escapeCloses_(escapeCloses) {
    naturalWidths_.resize(columns_.size());
    for (std::size_t c = 0; c < columns_.size(); ++c) {
        naturalWidths_[c] = displayWidth(columns_[c].header);
        for (const Row& row : rows_) {
            if (c < row.size()) naturalWidths_[c] = std::max(naturalWidths_[c], displayWidth(row[c]));
        }
    }
    widths_ = naturalWidths_;
}

// Make the table fit the screen. Narrow columns keep their natural width; the wide ones
// are capped at a common maximum chosen so that everything fits (cells are cut with "...").
void TableView::fitWidths(int screenWidth) {
    widths_ = naturalWidths_;
    if (widths_.empty()) return;

    const std::size_t screen = screenWidth > 0 ? static_cast<std::size_t>(screenWidth) : 80;
    // +1: trailing space of the highlighted row
    const std::size_t overhead = kPrefix + 1 + kGap * (widths_.size() - 1);
    const std::size_t budget = screen > overhead + widths_.size() * kMinCol
                                   ? screen - overhead
                                   : widths_.size() * kMinCol;

    auto sumWithCap = [&](std::size_t cap) {
        std::size_t sum = 0;
        for (std::size_t w : naturalWidths_) sum += std::min(w, cap);
        return sum;
    };
    if (sumWithCap(~std::size_t{0}) <= budget) return;

    // Largest cap that still fits the budget.
    std::size_t cap = kMinCol;
    while (sumWithCap(cap + 1) <= budget) ++cap;

    // Hand the leftover space to the capped columns, leftmost first.
    std::size_t spare = budget - sumWithCap(cap);
    for (std::size_t c = 0; c < widths_.size(); ++c) {
        widths_[c] = std::min(naturalWidths_[c], cap);
        if (spare > 0 && naturalWidths_[c] > cap) {
            ++widths_[c];
            --spare;
        }
    }
}

// One line of cells, padded to the column widths and aligned per column.
std::string TableView::format(const Row& row, bool header) const {
    std::string line;
    for (std::size_t c = 0; c < columns_.size(); ++c) {
        const std::string empty;
        const std::string& raw = header ? columns_[c].header : (c < row.size() ? row[c] : empty);
        const std::string cell = truncate(raw, widths_[c]);
        const std::string pad(widths_[c] - displayWidth(cell), ' ');
        if (c > 0) line.append(kGap, ' ');
        line += columns_[c].align == Align::Right ? pad + cell : cell + pad;
    }
    return line;
}

void TableView::drawRows(std::size_t selected, std::size_t top, std::size_t visible, bool redraw) const {
    std::ostream& out = terminal().out();
    if (redraw) out << "\x1b[" << visible << 'A';  // back to the first visible row

    for (std::size_t i = top; i < top + visible; ++i) {
        const bool green = i < rowColors_.size() && rowColors_[i] == Color::Green;
        out << kClearLine;
        if (green) out << kGreen;
        if (i == selected) {
            out << kInverse << " > " << format(rows_[i], false) << ' ' << kReset << '\n';
        } else {
            out << "   " << format(rows_[i], false) << kReset << '\n';
        }
    }
    out.flush();
}

void TableView::onShow() {
    std::ostream& out = terminal().out();
    selection_.reset();
    outcome_ = Outcome::Cancelled;

    std::size_t selected = initial_;
    std::size_t top = 0;
    bool firstPass = true;

    // One pass per window size: a resize starts over with the new dimensions.
    while (true) {
        if (!firstPass) resetScreen();
        firstPass = false;

        const int screenWidth = terminal().width();
        fitWidths(screenWidth);

        if (!heading_.empty()) {
            out << tail(heading_, static_cast<std::size_t>(std::max(screenWidth - 1, 4))) << '\n';
        }

        // Column header and separator.
        out << "   " << format({}, true) << '\n';
        std::size_t total = 0;
        for (std::size_t c = 0; c < widths_.size(); ++c) total += widths_[c] + (c > 0 ? kGap : 0);
        out << "   " << std::string(total, '-') << '\n';

        if (rows_.empty()) {
            out << "   (nothing to show)\n";
            terminal().waitForKey();
            return;
        }

        // Rows that fit: screen height minus app bar, heading, column header, separator,
        // and one spare line so the screen never scrolls.
        const std::size_t above = 1 + (heading_.empty() ? 0 : 1) + 2;
        const std::size_t height = static_cast<std::size_t>(std::max(terminal().height(), 1));
        const std::size_t available = height > above + 1 ? height - above - 1 : 1;
        const std::size_t visible = std::min(rows_.size(), std::max<std::size_t>(available, 1));

        selected = std::min(selected, rows_.size() - 1);
        auto scrollIntoView = [&] {
            top = std::min(top, rows_.size() - visible);  // no blank space below the last row
            if (selected < top) top = selected;
            if (selected >= top + visible) top = selected + 1 - visible;
        };
        scrollIntoView();

        out << kHideCursor;
        drawRows(selected, top, visible, false);

        const std::size_t last = rows_.size() - 1;
        bool resized = false;
        while (!resized) {
            const Key key = terminal().readKey();
            if (key != Key::I && key != Key::Other) typed_.clear();
            switch (key) {
                case Key::Up:
                    selected = selected == 0 ? 0 : selected - 1;
                    break;
                case Key::Down:
                    selected = selected == last ? last : selected + 1;
                    break;
                case Key::PageUp:
                    selected = selected > visible ? selected - visible : 0;
                    break;
                case Key::PageDown:
                    selected = std::min(last, selected + visible);
                    break;
                case Key::Home:
                    selected = 0;
                    break;
                case Key::End:
                    selected = last;
                    break;
                case Key::Enter:
                    selection_ = selected;
                    outcome_ = Outcome::Selected;
                    out << kShowCursor;
                    return;
                case Key::Backspace:
                    if (backspaceEnabled_) {
                        outcome_ = Outcome::Back;
                        out << kShowCursor;
                        return;
                    }
                    continue;
                case Key::Escape:
                    if (escapeCloses_) {
                        out << kShowCursor;
                        return;
                    }
                    continue;
                case Key::Eof:
                    out << kShowCursor;
                    return;
                case Key::Resize:
                    resized = true;
                    continue;
                case Key::Left:
                case Key::Right:
                case Key::Tab:
                    continue;
                case Key::I:
                case Key::Other:
                    if (!typeAhead(selected)) continue;
                    break;
            }
            scrollIntoView();
            drawRows(selected, top, visible, true);
        }
    }
}
