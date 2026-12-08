#include "file_browser.h"

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <ctime>
#include <string>
#include <system_error>
#include <vector>

#include "drives.h"  // formatSize
#include "message_view.h"
#include "table_view.h"

namespace fs = std::filesystem;

namespace {

struct Entry {
    fs::path filename;      // as the file system gave it
    std::string name;       // same, as UTF-8 for display
    std::wstring sortKey;   // lower-cased, for case-insensitive ordering
    bool isDir = false;
    std::string modified;   // "yyyy-MM-dd HH:mm", empty if unknown
    std::string size;       // "<DIR>" or "1.5 MB", empty if unknown
};

std::string toUtf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string formatTime(const fs::file_time_type& t) {
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
    const std::time_t tt = std::chrono::system_clock::to_time_t(sys);
    std::tm tm{};
    if (localtime_s(&tm, &tt) != 0) return {};
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

// Entries of `dir`: folders first, then files, each sorted by name.
// On failure returns an empty list and sets `ec`.
std::vector<Entry> listDirectory(const fs::path& dir, std::error_code& ec) {
    std::vector<Entry> entries;
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) return entries;

    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) break;
        std::error_code e;
        Entry entry;
        entry.filename = it->path().filename();
        entry.name = toUtf8(entry.filename);
        entry.sortKey = it->path().filename().wstring();
        std::transform(entry.sortKey.begin(), entry.sortKey.end(), entry.sortKey.begin(),
                       [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        entry.isDir = it->is_directory(e);

        const auto time = it->last_write_time(e);
        if (!e) entry.modified = formatTime(time);

        if (entry.isDir) {
            entry.size = "<DIR>";
        } else {
            const auto bytes = it->file_size(e);
            if (!e) entry.size = formatSize(bytes);
        }
        entries.push_back(std::move(entry));
    }

    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.isDir != b.isDir) return a.isDir;  // directories first
        return a.sortKey < b.sortKey;
    });
    return entries;
}

bool hasParent(const fs::path& p) { return p != p.root_path(); }

}  // namespace

BrowseResult browseFiles(Terminal& terminal, const fs::path& start) {
    fs::path current = start;
    std::string cameFrom;  // folder we just left, so it is highlighted when we return

    while (true) {
        // At the top of a drive ".." still shows; it leads to the drive list.
        const bool atRoot = !hasParent(current);

        std::error_code ec;
        const std::vector<Entry> entries = listDirectory(current, ec);
        if (ec) {
            MessageView(terminal, "Cannot open " + toUtf8(current) + "\n" + ec.message()).show();
            if (atRoot) return {BrowseResult::Kind::AboveRoot, {}};  // unreadable drive: back to the drive list
            cameFrom = toUtf8(current.filename());
            current = current.parent_path();
            continue;
        }

        std::vector<TableView::Row> rows;
        std::vector<bool> isDirRow;  // directories are shown in green
        rows.push_back({"..", "", ""});  // row 0 is always ".."
        isDirRow.push_back(true);
        for (const Entry& e : entries) {
            rows.push_back({e.name, e.modified, e.size});
            isDirRow.push_back(e.isDir);
        }

        TableView view(terminal,
                       {{"Name"}, {"Date modified"}, {"Size", TableView::Align::Right}},
                       std::move(rows));
        for (std::size_t i = 0; i < isDirRow.size(); ++i) {
            if (isDirRow[i]) view.setRowColor(i, TableView::Color::Green);
        }
        view.setHeading(toUtf8(current));
        view.setBackspaceEnabled(true);

        if (!cameFrom.empty()) {
            const auto found = std::find_if(entries.begin(), entries.end(),
                                            [&](const Entry& e) { return e.name == cameFrom; });
            if (found != entries.end()) {
                view.setInitialSelection(static_cast<std::size_t>(found - entries.begin()) + 1);
            }
        }
        cameFrom.clear();

        view.show();

        if (view.outcome() == TableView::Outcome::Cancelled) {
            return {BrowseResult::Kind::Cancelled, {}};  // Esc: leave the browser
        }

        // Backspace, or Enter on "..": one level up.
        const auto selection = view.selection();
        if (view.outcome() == TableView::Outcome::Back || *selection == 0) {
            if (atRoot) return {BrowseResult::Kind::AboveRoot, {}};
            cameFrom = toUtf8(current.filename());
            current = current.parent_path();
            continue;
        }

        const Entry& chosen = entries[*selection - 1];
        const fs::path path = current / chosen.filename;
        if (chosen.isDir) {
            current = path;
        } else {
            return {BrowseResult::Kind::File, path};
        }
    }
}
