#pragma once

#include <cstddef>
#include <functional>
#include <utility>

#include "menu.h"
#include "view.h"

// A View that renders a Menu and navigates it with keys.
//
//   Up / Down  move the highlight (stops at the first / last item)
//   Enter      run the highlighted item (or close the view if it is an exit item)
//   Escape     close the view without selecting, unless escapeCloses is false
//
// Pass escapeCloses = false for the top-level menu; it then needs an exit item.
class MenuView : public View {
public:
    // Creates the menu. Called each time the view is about to (re)draw, so a menu
    // can change with the application state (items added, removed, retitled).
    using MenuBuilder = std::function<Menu()>;

    MenuView(Terminal& terminal, MenuBuilder builder, bool escapeCloses = true)
        : View(terminal), build_(std::move(builder)), menu_(build_()), escapeCloses_(escapeCloses) {}

    // A menu that never changes.
    MenuView(Terminal& terminal, Menu menu, bool escapeCloses = true)
        : MenuView(terminal, MenuBuilder([m = std::move(menu)] { return m; }), escapeCloses) {}

protected:
    void onShow() override;

private:
    void draw(std::size_t selected, bool redraw) const;

    MenuBuilder build_;
    Menu menu_;
    bool escapeCloses_;
};
