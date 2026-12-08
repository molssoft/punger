#include "drive_picker.h"

#include "table_view.h"

std::optional<DriveInfo> pickDrive(Terminal& terminal) {
    const std::vector<DriveInfo> drives = listDrives();

    std::vector<TableView::Row> rows;
    for (const DriveInfo& d : drives) {
        const std::string letter = d.root.substr(0, 2);  // "C:\" -> "C:"
        rows.push_back({letter, d.label, d.sizeKnown ? formatSize(d.totalBytes) : "-"});
    }

    TableView view(terminal,
                   {{"Drive"}, {"Label"}, {"Size", TableView::Align::Right}},
                   std::move(rows));
    view.show();

    if (const auto index = view.selection()) return drives[*index];
    return std::nullopt;
}
