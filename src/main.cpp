#include <iostream>

#include "console.h"
#include "menu.h"
#include "menu_screen.h"

int main() {
    console::init();
    MenuScreen screen(std::cout, console::readKey, console::width);

    Menu main("Punger");
    main.add("Open binary", [&] {
            screen.clear();
            std::cout << "Open binary not implemented yet.\n";
            screen.waitForKey();
        })
        .addExit();

    screen.run(main, /*escapeCloses=*/false);  // top level: only the Exit item leaves
    return 0;
}
