#include <iostream>

#include "console.h"
#include "menu.h"
#include "menu_view.h"
#include "message_view.h"
#include "terminal.h"

int main() {
    console::init();
    Terminal terminal(std::cout, console::readKey, console::width);

    MessageView openBinary(terminal, "Open binary not implemented yet.");

    Menu menu("");  // no sub-heading; the view header already says Punger
    menu.add("Open binary", [&] { openBinary.show(); })
        .addExit();

    // Top level: Esc does nothing, only the Exit item leaves.
    MenuView mainMenu(terminal, std::move(menu), /*escapeCloses=*/false);
    mainMenu.show();
    return 0;
}
