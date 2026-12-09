#include "console.h"

#include <cstdio>
#include <cstdlib>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace console {

std::filesystem::path executableDir() {
    wchar_t buf[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof buf / sizeof buf[0]));
    if (n == 0 || n >= sizeof buf / sizeof buf[0]) return {};
    return std::filesystem::path(buf).parent_path();
}

namespace {
DWORD g_originalInputMode = 0;
bool g_inputModeSaved = false;
void restoreInputMode() {
    if (g_inputModeSaved) SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), g_originalInputMode);
}
}  // namespace

void init() {
    SetConsoleOutputCP(CP_UTF8);  // volume labels and file names may be non-ASCII
    // Raw key input (no line editing, Ctrl+C arrives as a key) plus window size events.
    // The console keeps this mode after we exit, so put it back.
    const HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
    if (hin != INVALID_HANDLE_VALUE && GetConsoleMode(hin, &g_originalInputMode)) {
        g_inputModeSaved = true;
        std::atexit(restoreInputMode);
        SetConsoleMode(hin, (g_originalInputMode & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT)) |
                                ENABLE_WINDOW_INPUT);
    }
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

namespace {
wchar_t g_typed = 0;
}

wchar_t typedChar() { return g_typed; }

Key readKey() {
    g_typed = 0;
    static const HANDLE in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         nullptr, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return Key::Eof;

    while (true) {
        INPUT_RECORD rec;
        DWORD count = 0;
        if (!ReadConsoleInputW(in, &rec, 1, &count) || count == 0) return Key::Eof;

        if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) return Key::Resize;
        if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) continue;

        const KEY_EVENT_RECORD& key = rec.Event.KeyEvent;
        {
            // A printable character, but not a Ctrl+letter combination (AltGr reports Ctrl+Alt).
            const DWORD ctrl = key.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED);
            const bool alt = (key.dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
            g_typed = key.uChar.UnicodeChar >= 32 && (ctrl == 0 || alt) ? key.uChar.UnicodeChar : 0;
        }
        if (key.uChar.UnicodeChar == 3 || key.uChar.UnicodeChar == 26) return Key::Eof;  // Ctrl+C, Ctrl+Z
        switch (key.wVirtualKeyCode) {
            case VK_RETURN: return Key::Enter;
            case VK_ESCAPE: return Key::Escape;
            case VK_BACK: return Key::Backspace;
            case VK_TAB: return Key::Tab;
            case VK_UP: return Key::Up;
            case VK_DOWN: return Key::Down;
            case VK_LEFT: return Key::Left;
            case VK_RIGHT: return Key::Right;
            case VK_PRIOR: return Key::PageUp;
            case VK_NEXT: return Key::PageDown;
            case VK_HOME: return Key::Home;
            case VK_END: return Key::End;
            case 'I': return Key::I;
            case VK_SHIFT: case VK_CONTROL: case VK_MENU: case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL:
                continue;  // modifiers alone are not keys
            default: return Key::Other;
        }
    }
}

}  // namespace console
