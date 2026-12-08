#pragma once

#include <optional>

#include "drives.h"
#include "terminal.h"

// Show all drives (letter, label, size) and let the user pick one.
// Returns empty if the user pressed Escape.
std::optional<DriveInfo> pickDrive(Terminal& terminal);
