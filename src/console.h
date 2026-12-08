#pragma once

#include "key.h"

namespace console {

// Enable ANSI escape sequence handling on the console. Call once at startup.
void init();

// Block until a key is pressed and translate it to a Key.
Key readKey();

}  // namespace console
