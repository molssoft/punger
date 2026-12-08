#include <iostream>

#include "console.h"
#include "drive_picker.h"
#include "file_browser.h"
#include "menu.h"
#include "menu_view.h"
#include "message_view.h"
#include "terminal.h"

int main() {
    console::init();
    Terminal terminal(std::cout, console::readKey, console::width, console::height);

    Menu menu("");  // no sub-heading; the view header already says Punger
    menu.add("Open binary", [&] {
            while (true) {
                const auto drive = pickDrive(terminal);
                if (!drive) return;  // Esc on the drive list: back to the menu

                // Esc at the top of a drive comes back here, to the drive list.
                const auto file = browseFiles(terminal, drive->root);
                if (!file) continue;

                const std::u8string name = file->u8string();
                MessageView(terminal, "Selected file:\n" + std::string(name.begin(), name.end())).show();
                return;
            }
        })
        .addExit();

    // Top level: Esc does nothing, only the Exit item leaves.
    MenuView mainMenu(terminal, std::move(menu), /*escapeCloses=*/false);
    mainMenu.show();
    return 0;
}
