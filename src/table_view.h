#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "view.h"

// A View that shows rows in aligned columns and lets the user pick one.
// Reusable for any list: drives, files, ...
//
//   Up / Down        move the highlight (stops at the first / last row)
//   PgUp / PgDn      move one page, Home / End jump to the first / last row
//   Enter            choose the highlighted row; selection() then returns its index
//   Escape           close without choosing (selection() is empty), unless escapeCloses is false
//   Backspace        close with Outcome::Back, if enabled with setBackspaceEnabled()
//   typing           highlights the first row whose first column starts with what was typed
//                    (case-insensitive; the typed text starts over after a second without typing)
//
// If there are more rows than fit on screen the list scrolls. Cells wider than the
// screen are shortened with "..." (narrow columns keep their width, wide ones share a common cap).
class TableView : public View {
public:
    enum class Align { Left, Right };

    struct Column {
        std::string header;
        Align align = Align::Left;
    };

    using Row = std::vector<std::string>;

    TableView(Terminal& terminal, std::vector<Column> columns, std::vector<Row> rows,
              bool escapeCloses = true);

    enum class Color { Default, Green };

    // Text color of a whole row (rows are Default unless set).
    void setRowColor(std::size_t row, Color color) {
        if (rowColors_.size() <= row) rowColors_.resize(row + 1, Color::Default);
        rowColors_[row] = color;
    }

    // Optional line shown above the table (e.g. the current folder).
    void setHeading(std::string heading) { heading_ = std::move(heading); }

    // Row that is highlighted when the view opens (default: the first).
    void setInitialSelection(std::size_t index) { initial_ = index; }

    // Let Backspace close the view too (reported as Outcome::Back). Off by default.
    void setBackspaceEnabled(bool enabled) { backspaceEnabled_ = enabled; }

    // How the last show() ended.
    enum class Outcome { Selected, Back, Cancelled };
    Outcome outcome() const { return outcome_; }

    // Index of the row chosen during the last show(), or empty if none was chosen.
    std::optional<std::size_t> selection() const { return selection_; }

protected:
    void onShow() override;

private:
    std::string format(const Row& row, bool header) const;
    void fitWidths(int screenWidth);
    bool typeAhead(std::size_t& selected);
    void drawRows(std::size_t selected, std::size_t top, std::size_t visible, bool redraw) const;

    std::vector<Column> columns_;
    std::vector<Row> rows_;
    std::vector<std::size_t> naturalWidths_;  // widest cell per column
    std::vector<std::size_t> widths_;         // widths actually used (after fitting)
    std::vector<Color> rowColors_;
    std::string heading_;
    std::size_t initial_ = 0;
    bool escapeCloses_;
    bool backspaceEnabled_ = false;
    Outcome outcome_ = Outcome::Cancelled;
    std::optional<std::size_t> selection_;
    std::u32string typed_;                       // type-ahead text
    std::chrono::steady_clock::time_point typedAt_;
};
