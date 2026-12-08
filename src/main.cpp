#include <filesystem>
#include <iostream>
#include <optional>
#include <system_error>

#include "console.h"
#include "drive_picker.h"
#include "file_browser.h"
#include "menu.h"
#include "menu_view.h"
#include "message_view.h"
#include "settings.h"
#include "terminal.h"

int main() {
    console::init();
    Terminal terminal(std::cout, console::readKey, console::width, console::height);

    Settings settings = Settings::load();

    Menu menu("");  // no sub-heading; the view header already says Punger
    menu.add("Open binary", [&] {
            // Start in the folder used last time, if it still exists.
            std::error_code ec;
            std::optional<std::filesystem::path> startFolder;
            if (!settings.lastFolder.empty() && std::filesystem::is_directory(settings.lastFolder, ec)) {
                startFolder = settings.lastFolder;
            }

            while (true) {
                std::filesystem::path start;
                if (startFolder) {
                    start = *startFolder;
                    startFolder.reset();
                } else {
                    const auto drive = pickDrive(terminal);
                    if (!drive) return;  // Esc on the drive list: back to the menu
                    start = drive->root;
                }

                // Esc leaves to the main menu; Backspace above the top of a drive
                // comes back here, to the drive list.
                const BrowseResult result = browseFiles(terminal, start);
                if (result.kind == BrowseResult::Kind::Cancelled) return;
                if (result.kind == BrowseResult::Kind::AboveRoot) continue;

                settings.lastFolder = result.file.parent_path();
                settings.save();

                const std::u8string name = result.file.u8string();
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
