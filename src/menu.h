#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

// A single selectable entry. The action runs when the entry is chosen.
// An item with `exits` set closes the menu it belongs to instead.
struct MenuItem {
    std::string label;
    std::function<void()> action;
    bool exits = false;
};

// Pure data: a title plus an ordered list of items. Knows nothing about display.
class Menu {
public:
    explicit Menu(std::string title) : title_(std::move(title)) {}

    Menu& add(std::string label, std::function<void()> action = {}) {
        items_.push_back({std::move(label), std::move(action), false});
        return *this;
    }

    // Item that closes this menu when selected.
    Menu& addExit(std::string label = "Exit") {
        items_.push_back({std::move(label), {}, true});
        return *this;
    }

    const std::string& title() const { return title_; }
    const std::vector<MenuItem>& items() const { return items_; }

private:
    std::string title_;
    std::vector<MenuItem> items_;
};
