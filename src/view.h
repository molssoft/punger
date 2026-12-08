#pragma once

#include "terminal.h"

// Base class for everything that takes over the whole screen.
// show() always clears the screen first, then lets the derived view draw itself
// and handle input until it is done. Derived views implement onShow().
class View {
public:
    static constexpr const char* kAppTitle = "Punger";

    explicit View(Terminal& terminal) : terminal_(terminal) {}
    virtual ~View() = default;

    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // Clear the screen, print the application header, then run the view.
    void show() {
        resetScreen();
        onShow();
    }

protected:
    virtual void onShow() = 0;

    // Start the screen over: clear it and print the header line at the top.
    // Views that redraw themselves from scratch must use this, not Terminal::clear().
    void resetScreen() const {
        terminal_.clear();
        terminal_.bar(kAppTitle);
    }

    Terminal& terminal() const { return terminal_; }

private:
    Terminal& terminal_;
};
