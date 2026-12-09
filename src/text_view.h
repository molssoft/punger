#pragma once

#include <string>
#include <vector>

#include "view.h"

// Shows lines of text in a scrollable page.
//
//   Up / Down        scroll one line
//   PgUp / PgDn      scroll one page, Home / End jump to the start / end
//   Escape           close
//
// Lines wider than the screen are cut off.
class TextView : public View {
public:
    TextView(Terminal& terminal, std::string heading, const std::string& text);

protected:
    void onShow() override;

private:
    std::string heading_;
    std::vector<std::string> lines_;
};
