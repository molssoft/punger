#include <iostream>

#include "console.h"
#include "drive_picker.h"
#include "menu.h"
#include "menu_view.h"
#include "message_view.h"
#include "terminal.h"

int main() {
    console::init();
    Terminal terminal(std::cout, console::readKey, console::width);

    Menu menu("");  // no sub-heading; the view header already says Punger
    menu.add("Open binary", [&] {
            const auto drive = pickDrive(terminal);
            if (!drive) return;  // Esc: back to the menu
            MessageView(terminal, "Selected drive " + drive->root + " (file browsing not implemented yet).").show();
        })
        .addExit();

    // Top level: Esc does nothing, only the Exit item leaves.
    MenuView mainMenu(terminal, std::move(menu), /*escapeCloses=*/false);
    mainMenu.show();
    return 0;
}
