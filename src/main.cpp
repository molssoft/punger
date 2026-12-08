#include <iostream>

#include "menu.h"
#include "menu_screen.h"

int main() {
    Menu main("Punger");
    main.add("New game", [] { std::cout << "Starting new game...\n"; })
        .add("Options", [] { std::cout << "Options not implemented yet.\n"; });

    MenuScreen screen(std::cout, std::cin);
    screen.run(main);
    return 0;
}
