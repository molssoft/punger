#pragma once

// Logical keys the UI cares about, independent of the platform.
enum class Key { Up, Down, Left, Right, Tab, PageUp, PageDown, Home, End, Enter, Escape, Backspace, Other, Eof, I,
                 Resize };  // Resize: the console window changed size; views redraw from scratch
