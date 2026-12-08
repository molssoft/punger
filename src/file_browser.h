#pragma once

#include <filesystem>
#include <optional>

#include "terminal.h"

// Browse the file system starting at `start`, using a TableView of
// Name / Date modified / Size. Directories come first.
//
//   Enter on a folder   open it
//   Enter on ".."       go up one level
//   Enter on a file     return that file's path
//   Escape              go up one level; at the root of `start`'s drive, give up
//
// Returns empty if the user backed out past the root.
std::optional<std::filesystem::path> browseFiles(Terminal& terminal, const std::filesystem::path& start);
