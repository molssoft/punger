#pragma once

#include <functional>
#include <iosfwd>
#include <string>

#include "key.h"
#include "menu.h"

// The view: renders a Menu to a stream and navigates it with keys.
// Output stream and key source are injected so it can be tested without a console.
//
//   Up / Down  move the highlight (wraps around)
//   Enter      run the highlighted item (or close the menu if it is an exit item)
//   Escape     close the menu without selecting, unless escapeCloses is false
class MenuScreen {
public:
    using KeyReader = std::function<Key()>;

    using WidthReader = std::function<int()>;

    MenuScreen(std::ostream& out, KeyReader readKey, WidthReader width = [] { return 80; })
        : out_(out), readKey_(std::move(readKey)), width_(std::move(width)) {}

    // Show the menu and handle input until it is closed.
    // Pass escapeCloses = false for the top-level menu; it then needs an exit item.
    void run(const Menu& menu, bool escapeCloses = true) const;

    // Clear the screen and move the cursor to the top-left corner.
    // Every view should call this before drawing itself.
    void clear() const;

    // Print a prompt and block until any key is pressed.
    void waitForKey(const std::string& prompt = "Press any key to continue...") const;

private:
    void draw(const Menu& menu, std::size_t selected, bool redraw) const;

    std::ostream& out_;
    KeyReader readKey_;
    WidthReader width_;
};
