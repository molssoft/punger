#pragma once

#include <string>
#include <utility>

#include "view.h"

// Shows a text message and waits for a key.
class MessageView : public View {
public:
    MessageView(Terminal& terminal, std::string text)
        : View(terminal), text_(std::move(text)) {}

protected:
    void onShow() override {
        terminal().out() << text_ << '\n';
        terminal().waitForKey();
    }

private:
    std::string text_;
};
