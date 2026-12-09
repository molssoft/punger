#pragma once

#include <filesystem>

#include "key.h"

namespace console {

// Enable ANSI escape sequence handling on the console. Call once at startup.
void init();

// Current console width in columns (80 if it cannot be determined).
int width();

// Current console height in rows (30 if it cannot be determined).
int height();

// The folder punger.exe is in (empty if it cannot be determined).
std::filesystem::path executableDir();

// Block until a key is pressed and translate it to a Key.
Key readKey();
// The printable character of the key press the last readKey() returned, 0 if it was not one.
wchar_t typedChar();

}  // namespace console
