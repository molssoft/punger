#pragma once

#include <functional>
#include <ostream>
#include <string>
#include <utility>

#include "key.h"

// The console as seen by views: where to write, where keys come from, how wide it is.
// Injected so views can be tested without a real console.
class Terminal {
public:
    using KeyReader = std::function<Key()>;
    using WidthReader = std::function<int()>;
    using CharReader = std::function<wchar_t()>;

    Terminal(std::ostream& out, KeyReader readKey, WidthReader width = [] { return 80; },
             WidthReader height = [] { return 30; },
             CharReader typedChar = [] { return wchar_t{0}; })
        : out_(out), readKey_(std::move(readKey)), width_(std::move(width)), height_(std::move(height)),
          typedChar_(std::move(typedChar)) {}

    std::ostream& out() const { return out_; }
    Key readKey() const { return readKey_(); }
    int width() const { return width_(); }
    int height() const { return height_(); }
    // The printable character of the last key read, 0 if it was not one (see Key::I and Key::Other).
    wchar_t typedChar() const { return typedChar_(); }

    // Clear the screen and the scrollback buffer (so earlier views cannot be scrolled back to),
    // and move the cursor to the top-left corner.
    void clear() const {
        out_ << "\x1b[2J\x1b[3J\x1b[H";
        out_.flush();
    }

    // Print text centred in a full-width bar of '='.
    void bar(const std::string& text) const {
        const std::string label = " " + text + " ";
        const int total = width_();
        const int size = static_cast<int>(label.size());
        const int fill = total > size ? total - size : 0;
        const int left = fill / 2;
        out_ << std::string(left, '=') << label << std::string(fill - left, '=') << '\n';
    }

    // Print a prompt and block until any key is pressed.
    void waitForKey(const std::string& prompt = "Press any key to continue...") const {
        out_ << '\n' << prompt << std::flush;
        while (readKey_() == Key::Resize) {}  // a resize is not a key press
        out_ << '\n';
    }

private:
    std::ostream& out_;
    KeyReader readKey_;
    WidthReader width_;
    WidthReader height_;
    CharReader typedChar_;
};
