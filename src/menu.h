#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

// A single selectable entry. The action runs when the entry is chosen.
struct MenuItem {
    std::string label;
    std::function<void()> action;
};

// Pure data: a title plus an ordered list of items. Knows nothing about display.
class Menu {
public:
    explicit Menu(std::string title) : title_(std::move(title)) {}

    Menu& add(std::string label, std::function<void()> action = {}) {
        items_.push_back({std::move(label), std::move(action)});
        return *this;
    }

    const std::string& title() const { return title_; }
    const std::vector<MenuItem>& items() const { return items_; }

private:
    std::string title_;
    std::vector<MenuItem> items_;
};
