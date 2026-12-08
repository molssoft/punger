#include "table_view.h"

#include <algorithm>
#include <ostream>

namespace {
constexpr const char* kHideCursor = "\x1b[?25l";
constexpr const char* kShowCursor = "\x1b[?25h";
constexpr const char* kClearLine = "\x1b[2K\r";
constexpr const char* kInverse = "\x1b[7m";
constexpr const char* kReset = "\x1b[0m";
constexpr std::size_t kGap = 3;  // spaces between columns

// Number of characters on screen for a UTF-8 string (skips continuation bytes).
std::size_t displayWidth(const std::string& s) {
    return static_cast<std::size_t>(
        std::count_if(s.begin(), s.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}
}  // namespace

TableView::TableView(Terminal& terminal, std::vector<Column> columns, std::vector<Row> rows,
                     bool escapeCloses)
    : View(terminal),
      columns_(std::move(columns)),
      rows_(std::move(rows)),
      escapeCloses_(escapeCloses) {
    widths_.resize(columns_.size());
    for (std::size_t c = 0; c < columns_.size(); ++c) {
        widths_[c] = displayWidth(columns_[c].header);
        for (const Row& row : rows_) {
            if (c < row.size()) widths_[c] = std::max(widths_[c], displayWidth(row[c]));
        }
    }
}

// One line of cells, padded to the column widths and aligned per column.
std::string TableView::format(const Row& row, bool header) const {
    std::string line;
    for (std::size_t c = 0; c < columns_.size(); ++c) {
        const std::string empty;
        const std::string& cell = header ? columns_[c].header : (c < row.size() ? row[c] : empty);
        const std::string pad(widths_[c] - displayWidth(cell), ' ');
        if (c > 0) line.append(kGap, ' ');
        line += columns_[c].align == Align::Right ? pad + cell : cell + pad;
    }
    return line;
}

void TableView::drawRows(std::size_t selected, bool redraw) const {
    std::ostream& out = terminal().out();
    if (redraw) out << "\x1b[" << rows_.size() << 'A';  // back to the first row

    for (std::size_t i = 0; i < rows_.size(); ++i) {
        out << kClearLine;
        if (i == selected) {
            out << kInverse << " > " << format(rows_[i], false) << ' ' << kReset << '\n';
        } else {
            out << "   " << format(rows_[i], false) << '\n';
        }
    }
    out.flush();
}

void TableView::onShow() {
    std::ostream& out = terminal().out();
    selection_.reset();

    // Header and separator.
    out << "   " << format({}, true) << '\n';
    std::size_t total = 0;
    for (std::size_t c = 0; c < widths_.size(); ++c) total += widths_[c] + (c > 0 ? kGap : 0);
    out << "   " << std::string(total, '-') << '\n';

    if (rows_.empty()) {
        out << "   (nothing to show)\n";
        terminal().waitForKey();
        return;
    }

    std::size_t selected = 0;
    out << kHideCursor;
    drawRows(selected, false);

    while (true) {
        switch (terminal().readKey()) {
            case Key::Up:
                selected = (selected + rows_.size() - 1) % rows_.size();
                drawRows(selected, true);
                break;
            case Key::Down:
                selected = (selected + 1) % rows_.size();
                drawRows(selected, true);
                break;
            case Key::Enter:
                selection_ = selected;
                out << kShowCursor;
                return;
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
}
