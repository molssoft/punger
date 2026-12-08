#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "view.h"

// A View that shows rows in aligned columns and lets the user pick one.
// Reusable for any list: drives, files, ...
//
//   Up / Down  move the highlight (wraps around)
//   Enter      choose the highlighted row; selection() then returns its index
//   Escape     close without choosing (selection() is empty), unless escapeCloses is false
//
// Not yet handled: more rows than fit on screen (no scrolling).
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

    // Index of the row chosen during the last show(), or empty if none was chosen.
    std::optional<std::size_t> selection() const { return selection_; }

protected:
    void onShow() override;

private:
    std::string format(const Row& row, bool header) const;
    void drawRows(std::size_t selected, bool redraw) const;

    std::vector<Column> columns_;
    std::vector<Row> rows_;
    std::vector<std::size_t> widths_;  // display width of each column
    bool escapeCloses_;
    std::optional<std::size_t> selection_;
};
