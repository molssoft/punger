#pragma once

#include <cstddef>
#include <utility>

#include "menu.h"
#include "view.h"

// A View that renders a Menu and navigates it with keys.
//
//   Up / Down  move the highlight (wraps around)
//   Enter      run the highlighted item (or close the view if it is an exit item)
//   Escape     close the view without selecting, unless escapeCloses is false
//
// Pass escapeCloses = false for the top-level menu; it then needs an exit item.
class MenuView : public View {
public:
    MenuView(Terminal& terminal, Menu menu, bool escapeCloses = true)
        : View(terminal), menu_(std::move(menu)), escapeCloses_(escapeCloses) {}

protected:
    void onShow() override;

private:
    void draw(std::size_t selected, bool redraw) const;

    Menu menu_;
    bool escapeCloses_;
};
