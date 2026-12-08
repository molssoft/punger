#pragma once

#include <cstddef>
#include <iosfwd>
#include <optional>

#include "menu.h"

// The view: renders a Menu to a stream and reads the user's choice.
// Streams are injected so the screen can be tested without a console.
class MenuScreen {
public:
    MenuScreen(std::ostream& out, std::istream& in) : out_(out), in_(in) {}

    // Draw the menu. Items are numbered from 1; 0 is always "Exit".
    void render(const Menu& menu) const;

    // Prompt until a valid choice is entered.
    // Returns the item index, or nullopt for Exit / end of input.
    std::optional<std::size_t> readChoice(const Menu& menu) const;

    // Show the menu, run the chosen item's action, repeat until Exit.
    void run(const Menu& menu) const;

private:
    std::ostream& out_;
    std::istream& in_;
};
