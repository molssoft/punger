#include "console.h"

#include <conio.h>
#include <cstdio>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace console {

void init() {
    const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
}

Key readKey() {
    const int c = _getch();
    switch (c) {
        case 13: return Key::Enter;
        case 27: return Key::Escape;
        case 3:  // Ctrl+C
        case 26: // Ctrl+Z
        case EOF: return Key::Eof;
        case 0:
        case 0xE0: {  // extended key: second code follows
            switch (_getch()) {
                case 72: return Key::Up;
                case 80: return Key::Down;
                default: return Key::Other;
            }
        }
        default: return Key::Other;
    }
}

}  // namespace console
