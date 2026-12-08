#include "console.h"

#include <conio.h>
#include <cstdio>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace console {

void init() {
    SetConsoleOutputCP(CP_UTF8);  // volume labels and file names may be non-ASCII
    const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
}

int width() {
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
        return info.srWindow.Right - info.srWindow.Left + 1;
    }
    return 80;
}

int height() {
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
        return info.srWindow.Bottom - info.srWindow.Top + 1;
    }
    return 30;
}

Key readKey() {
    const int c = _getch();
    switch (c) {
        case 13: return Key::Enter;
        case 27: return Key::Escape;
        case 8: return Key::Backspace;
        case 3:  // Ctrl+C
        case 26: // Ctrl+Z
        case EOF: return Key::Eof;
        case 0:
        case 0xE0: {  // extended key: second code follows
            switch (_getch()) {
                case 72: return Key::Up;
                case 80: return Key::Down;
                case 73: return Key::PageUp;
                case 81: return Key::PageDown;
                case 71: return Key::Home;
                case 79: return Key::End;
                default: return Key::Other;
            }
        }
        default: return Key::Other;
    }
}

}  // namespace console
