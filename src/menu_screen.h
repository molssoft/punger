#pragma once

#include <functional>
#include <iosfwd>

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

    MenuScreen(std::ostream& out, KeyReader readKey)
        : out_(out), readKey_(std::move(readKey)) {}

    // Show the menu and handle input until it is closed.
    // Pass escapeCloses = false for the top-level menu; it then needs an exit item.
    void run(const Menu& menu, bool escapeCloses = true) const;

private:
    void draw(const Menu& menu, std::size_t selected, bool redraw) const;

    std::ostream& out_;
    KeyReader readKey_;
};
