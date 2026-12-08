#pragma once

#include "key.h"

namespace console {

// Enable ANSI escape sequence handling on the console. Call once at startup.
void init();

// Current console width in columns (80 if it cannot be determined).
int width();

// Current console height in rows (30 if it cannot be determined).
int height();

// Block until a key is pressed and translate it to a Key.
Key readKey();

}  // namespace console
