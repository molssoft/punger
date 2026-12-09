#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "view.h"

class Disassembly;

// A View that shows a file as a hex dump: offset, 8 hex bytes, 8 ASCII characters and a
// column reserved for later use. Only printable ASCII (0x20..0x7E) is ever written to
// the screen; every other byte shows as '.'.
//
// A cursor marks one byte. It is drawn highlighted in the active column and underlined in
// the other one.
//
//   Left / Right     previous / next byte
//   Up / Down        same byte one row (8 bytes) up / down
//   PgUp / PgDn      one page up / down, Home / End jump to the start / end of the file
//   Tab              switch the active column (hex -> ASCII -> disassembly)
//
// In the disassembly column the cursor selects a whole instruction: Left / Right move to the
// previous / next decoded instruction, Up / Down to the first instruction of the previous / next row, and its bytes are highlighted in the hex and ASCII
// columns. In the other columns the instruction under the cursor is underlined.
//   Enter            on a call or jump with a constant target: move the cursor to the target
//   Backspace        go back to where the last followed branch started (the trail of Enters)
//   I                call the IR handler (see onIr) with the cursor position
//   Escape           close
class HexView : public View {
public:
    static constexpr std::size_t kBytesPerRow = 8;

    enum class Pane { Hex, Ascii, Asm };

    // `mark`: a file offset to start on. The cursor begins there, and from that byte to the end
    // of its row the dump is drawn in green, which stays so while the user moves around.
    // `disassembly`: source of the last column; may be null. Must outlive the view.
    HexView(Terminal& terminal, std::filesystem::path file, std::optional<std::uint64_t> mark = std::nullopt,
            Disassembly* disassembly = nullptr)
        : View(terminal), file_(std::move(file)), mark_(mark), disassembly_(disassembly) {}

    // Formatted text of one row (offset, hex, ASCII, disassembly); `bytes` holds 1..8 bytes.
    // Bytes from index `greenFrom` on are green (pass kBytesPerRow for none). The byte at index
    // `cursor` (kBytesPerRow for none) is highlighted in `active` and underlined in the other column. Bytes in [spanFrom, spanTo)
    // belong to the selected instruction: highlighted if `active` is Asm, else underlined.
    static std::string formatRow(std::uint64_t offset, const std::vector<std::uint8_t>& bytes,
                                 std::size_t greenFrom = kBytesPerRow, std::size_t cursor = kBytesPerRow,
                                 Pane active = Pane::Hex,
                                 const std::string& disasm = {},
                                 std::size_t spanFrom = 0, std::size_t spanTo = 0);

    // Called with the file offset of the cursor when I is pressed. The handler decides whether
    // there is anything to show there (the view neither knows nor cares). May be empty.
    std::function<void(std::uint64_t offset)> onIr;

protected:
    void onShow() override;

private:
    std::filesystem::path file_;
    std::optional<std::uint64_t> mark_;
    Disassembly* disassembly_;
};
