#pragma once

#include <filesystem>

#include "terminal.h"

struct BrowseResult {
    enum class Kind {
        File,       // the user picked `file`
        Cancelled,  // Esc: leave the browser entirely
        AboveRoot,  // Backspace at the top of a drive: the caller should show the drive list
    };
    Kind kind = Kind::Cancelled;
    std::filesystem::path file;  // set when kind == File
};

// Browse the file system starting at `start`, using a TableView of
// Name / Date modified / Size. Directories come first.
//
//   Enter on a folder   open it
//   Enter on ".."       go up one level (at the top of a drive: AboveRoot, the drive list)
//   Enter on a file     pick that file
//   Backspace           go up one level (above the root: AboveRoot)
//   Escape              leave the browser (Cancelled)
BrowseResult browseFiles(Terminal& terminal, const std::filesystem::path& start);
