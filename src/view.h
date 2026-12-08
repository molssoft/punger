#pragma once

#include "terminal.h"

// Base class for everything that takes over the whole screen.
// show() always clears the screen first, then lets the derived view draw itself
// and handle input until it is done. Derived views implement onShow().
class View {
public:
    explicit View(Terminal& terminal) : terminal_(terminal) {}
    virtual ~View() = default;

    View(const View&) = delete;
    View& operator=(const View&) = delete;

    void show() {
        terminal_.clear();
        onShow();
    }

protected:
    virtual void onShow() = 0;

    Terminal& terminal() const { return terminal_; }

private:
    Terminal& terminal_;
};
