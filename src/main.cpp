#include <filesystem>
#include <iostream>
#include <optional>
#include <system_error>

#include "console.h"
#include "drive_picker.h"
#include "file_browser.h"
#include "file_info.h"
#include "menu.h"
#include "menu_view.h"
#include "message_view.h"
#include "settings.h"
#include "terminal.h"

// The file chosen with "Open binary". While it is set, the main menu also offers "Show file info".
std::optional<std::filesystem::path> g_selectedFile;

namespace {

std::string toUtf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

}  // namespace

int main() {
    console::init();
    Terminal terminal(std::cout, console::readKey, console::width, console::height);

    Settings settings = Settings::load();

    // Pick a file, starting in the last used folder. Returns without changing
    // g_selectedFile if the user backs out.
    auto openBinary = [&] {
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

            g_selectedFile = result.file;
            settings.lastFolder = result.file.parent_path();
            settings.save();
            return;
        }
    };

    // Rebuilt every time the main menu is drawn, so it follows g_selectedFile.
    auto buildMainMenu = [&] {
        Menu menu(g_selectedFile ? "File: " + toUtf8(g_selectedFile->filename()) : "");
        menu.add("Open binary", openBinary);
        if (g_selectedFile) {
            menu.add("Show file info", [&] {
                MessageView(terminal, describeFile(*g_selectedFile)).show();
            });
        }
        menu.addExit();
        return menu;
    };

    // Top level: Esc does nothing, only the Exit item leaves.
    MenuView mainMenu(terminal, buildMainMenu, /*escapeCloses=*/false);
    mainMenu.show();
    return 0;
}
