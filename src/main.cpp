#include <iostream>

#include "console.h"
#include "menu.h"
#include "menu_screen.h"

int main() {
    console::init();
    MenuScreen screen(std::cout, console::readKey, console::width);

    Menu options("Options");
    options.add("Sound", [] { std::cout << "Sound options...\n"; })
           .add("Video", [] { std::cout << "Video options...\n"; });

    Menu main("Punger");
    main.add("New game", [] { std::cout << "Starting new game...\n"; })
        .add("Options", [&] { screen.run(options); })  // Esc returns to the main menu
        .addExit();

    screen.run(main, /*escapeCloses=*/false);  // top level: only the Exit item leaves
    return 0;
}
