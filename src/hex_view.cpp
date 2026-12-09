#include "hex_view.h"

#include "disassembly.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <optional>
#include <ostream>
#include <system_error>

namespace {
constexpr const char* kHideCursor = "\x1b[?25l";
constexpr const char* kShowCursor = "\x1b[?25h";
constexpr const char* kGreen = "\x1b[32m";
constexpr const char* kInverse = "\x1b[7m";
constexpr const char* kUnderline = "\x1b[4m";
constexpr const char* kReset = "\x1b[0m";
constexpr const char* kClearLine = "\x1b[2K\r";

// Screen column where the disassembly text starts: 8 + 3 + 23 + 3 + 8 + 3.
constexpr std::size_t kAsmColumn = 48;
constexpr const char* kDisasmHeader = "Disassembly";

char printable(std::uint8_t b) { return b >= 0x20 && b <= 0x7E ? static_cast<char>(b) : '.'; }
}  // namespace

std::string HexView::formatRow(std::uint64_t offset, const std::vector<std::uint8_t>& bytes,
                               std::size_t greenFrom, std::size_t cursor, Pane active,
                               const std::string& disasm, std::size_t spanFrom, std::size_t spanTo) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%08llX", static_cast<unsigned long long>(offset));
    std::string line = buf;
    line += "   ";

    // One cell wrapped in its color / cursor codes.
    auto styled = [&](std::size_t i, Pane pane, const std::string& text) {
        std::string style;
        if (i >= greenFrom) style += kGreen;
        // The cursor byte wins over the instruction highlight, so it stays visible inside it.
        if (i == cursor && active != Pane::Asm) style += pane == active ? kInverse : kUnderline;
        else if (i >= spanFrom && i < spanTo) style += active == Pane::Asm ? kInverse : kUnderline;
        return style.empty() ? text : style + text + kReset;
    };

    for (std::size_t i = 0; i < kBytesPerRow; ++i) {
        std::string cell = "  ";
        if (i < bytes.size()) {
            std::snprintf(buf, sizeof buf, "%02X", bytes[i]);
            cell = buf;
        }
        line += styled(i, Pane::Hex, cell);
        if (i + 1 < kBytesPerRow) line += ' ';
    }
    line += "   ";
    for (std::size_t i = 0; i < kBytesPerRow; ++i) {
        line += styled(i, Pane::Ascii, std::string(1, i < bytes.size() ? printable(bytes[i]) : ' '));
    }
    return line + "   " + disasm;
}

void HexView::onShow() {
    std::ostream& out = terminal().out();

    std::error_code ec;
    const std::uint64_t size = std::filesystem::file_size(file_, ec);
    std::ifstream in(file_, std::ios::binary);
    if (ec || !in) {
        out << "Cannot read " << file_.filename().string() << '\n';
        terminal().waitForKey();
        return;
    }
    if (size == 0) {
        out << "The file is empty.\n";
        terminal().waitForKey();
        return;
    }

    const std::uint64_t rowCount = (size + kBytesPerRow - 1) / kBytesPerRow;

    const std::uint64_t last = size - 1;

    // Moves `pos` to the start of the instruction covering it, else to the next or previous one.
    auto snapToInstruction = [&](std::uint64_t& pos) {
        if (!disassembly_) return false;
        if (auto i = disassembly_->instructionAt(pos)) { pos = i->offset; return true; }
        if (auto n = disassembly_->nextInstruction(pos)) { pos = *n; return true; }
        if (auto q = disassembly_->previousInstruction(pos)) { pos = *q; return true; }
        return false;
    };

    std::uint64_t cursor = std::min(mark_.value_or(0), last);
    std::uint64_t top = 0;
    Pane pane = Pane::Hex;
    std::vector<std::uint64_t> trail;  // where each followed call / jump started
    out << kHideCursor;

    bool redraw = false;  // the rows are on screen already: move back up instead of starting at the top
    bool firstFrame = true;
    while (true) {
        // Sized afresh for every frame, so a resized window is picked up.
        // Lines above the rows: app bar, header, separator. Below: status line and one spare
        // line so the screen never scrolls.
        const std::size_t height = static_cast<std::size_t>(std::max(terminal().height(), 1));
        const std::size_t available = height > 6 ? height - 5 : 1;
        const std::size_t visible = static_cast<std::size_t>(std::min<std::uint64_t>(rowCount, available));
        const std::uint64_t maxTop = rowCount - visible;

        // Room left for the disassembly column; longer text is cut so a row never wraps.
        const std::size_t termWidth = static_cast<std::size_t>(std::max(terminal().width(), 1));
        const std::size_t asmWidth = termWidth > kAsmColumn + 1 ? termWidth - kAsmColumn - 1 : 0;

        // Keep the cursor on screen; a fresh view puts its row at the top.
        const std::uint64_t cursorRow = cursor / kBytesPerRow;
        if (firstFrame) top = std::min(maxTop, cursorRow);
        top = std::min(top, maxTop);  // no blank rows after a window grew
        if (cursorRow < top) top = cursorRow;
        if (cursorRow >= top + visible) top = cursorRow + 1 - visible;

        if (redraw) out << "\x1b[" << visible + 3 << 'A';  // back to the header

        // The header; the column the cursor is in is green.
        auto head = [&](Pane p, const std::string& text) {
            return pane == p ? std::string(kGreen) + text + kReset : text;
        };
        const std::string header = "Offset     " + head(Pane::Hex, "00 01 02 03 04 05 06 07") + "   " +
                                   head(Pane::Ascii, "ASCII") + "      " + head(Pane::Asm, kDisasmHeader);
        out << kClearLine << header << '\n' << kClearLine << std::string(48 + sizeof(kDisasmHeader) - 1, '-') << '\n';

        std::uint8_t cursorByte = 0;
        const std::optional<Disassembly::Instruction> span =
            disassembly_ ? disassembly_->instructionAt(cursor) : std::nullopt;
        for (std::size_t r = 0; r < visible; ++r) {
            const std::uint64_t row = top + r;
            const std::uint64_t offset = row * kBytesPerRow;
            std::vector<std::uint8_t> bytes(kBytesPerRow);
            in.clear();
            in.seekg(static_cast<std::streamoff>(offset));
            in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(kBytesPerRow));
            bytes.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));

            const std::size_t greenFrom = mark_ && *mark_ / kBytesPerRow == row
                                              ? static_cast<std::size_t>(*mark_ % kBytesPerRow)
                                              : kBytesPerRow;
            std::size_t cursorIdx = kBytesPerRow;
            if (row == cursorRow) {
                cursorIdx = static_cast<std::size_t>(cursor % kBytesPerRow);
                if (cursorIdx < bytes.size()) cursorByte = bytes[cursorIdx];
            }
            // The instruction under the cursor, as a byte range within this row.
            std::size_t spanFrom = 0, spanTo = 0;
            if (span) {
                const std::uint64_t rowEnd = offset + bytes.size();
                const std::uint64_t spanEnd = span->offset + span->length;
                if (span->offset < rowEnd && spanEnd > offset) {
                    spanFrom = static_cast<std::size_t>(std::max(span->offset, offset) - offset);
                    spanTo = static_cast<std::size_t>(std::min(spanEnd, rowEnd) - offset);
                }
            }
            std::string disasm;
            if (disassembly_) {
                const Disassembly::Highlight hl{span ? span->offset : 0, pane == Pane::Asm ? kInverse : kUnderline, kReset};
                disasm = disassembly_->rowText(offset, bytes.size(), span ? &hl : nullptr, asmWidth);
            }
            out << kClearLine << formatRow(offset, bytes, greenFrom, cursorIdx, pane, disasm, spanFrom, spanTo) << '\n';
        }

        char status[240];
        const char* paneName = pane == Pane::Hex ? "HEX" : pane == Pane::Ascii ? "ASCII" : "ASM";
        std::snprintf(status, sizeof status, "%08llX of %08llX: %02X '%c'   [%s]  Arrows move, Tab switches column, Enter follows call/jump, Backspace goes back, Esc closes",
                      static_cast<unsigned long long>(cursor), static_cast<unsigned long long>(size), cursorByte,
                      printable(cursorByte), paneName);
        std::string statusLine = status;
        if (span) {
            // Which bytes make up the instruction.
            std::string codes;
            std::ifstream f(file_, std::ios::binary);
            f.seekg(static_cast<std::streamoff>(span->offset));
            for (std::uint32_t k = 0; k < span->length; ++k) {
                char hexByte[4];
                const int ch = f.get();
                std::snprintf(hexByte, sizeof hexByte, "%02X", ch & 0xFF);
                codes += (k ? " " : "") + std::string(hexByte);
            }
            char head[48];
            std::snprintf(head, sizeof head, "%08llX +%u: ", static_cast<unsigned long long>(span->offset), span->length);
            statusLine = std::string(head) + codes + "  =  " + span->text + "   [" + paneName + "]  Tab switches column";
        }
        if (statusLine.size() >= termWidth) statusLine.resize(termWidth - 1);  // never wrap
        out << kClearLine << statusLine << '\n';
        out.flush();
        redraw = true;
        firstFrame = false;

        // Wait for a key that actually changes something.
        while (true) {
            const std::uint64_t beforeCursor = cursor;
            const Pane beforePane = pane;
            bool redrawNow = false;
            const std::uint64_t page = static_cast<std::uint64_t>(visible) * kBytesPerRow;
            const Key key = terminal().readKey();
            if (key == Key::Resize) {
                resetScreen();  // new window size: draw everything again
                out << kHideCursor;
                redraw = false;
                break;
            }
            switch (key) {
                case Key::Left:
                    if (pane == Pane::Asm) {
                        if (auto q = disassembly_->previousInstruction(cursor)) cursor = *q;
                    } else {
                        cursor = cursor == 0 ? 0 : cursor - 1;
                    }
                    break;
                case Key::Right:
                    if (pane == Pane::Asm) {
                        if (auto n = disassembly_->nextInstruction(cursor)) cursor = *n;
                    } else {
                        cursor = std::min(last, cursor + 1);
                    }
                    break;
                case Key::Up:
                    if (pane == Pane::Asm) {
                        // The first instruction of the nearest earlier row that has one.
                        const std::uint64_t rowStart = cursor / kBytesPerRow * kBytesPerRow;
                        if (auto q = disassembly_->previousInstruction(rowStart)) {
                            const std::uint64_t targetRow = *q / kBytesPerRow * kBytesPerRow;
                            std::uint64_t first = *q;
                            while (auto e = disassembly_->previousInstruction(first)) {
                                if (*e < targetRow) break;
                                first = *e;
                            }
                            cursor = first;
                        }
                    } else {
                        cursor = cursor >= kBytesPerRow ? cursor - kBytesPerRow : cursor;
                    }
                    break;
                case Key::Down:
                    if (pane == Pane::Asm) {
                        // The first instruction of the nearest later row that has one.
                        const std::uint64_t rowEnd = cursor / kBytesPerRow * kBytesPerRow + kBytesPerRow;
                        if (auto n = disassembly_->nextInstruction(rowEnd - 1)) cursor = *n;
                    } else {
                        cursor = cursor + kBytesPerRow <= last ? cursor + kBytesPerRow : cursor;
                    }
                    break;
                case Key::PageUp:   cursor = cursor >= page ? cursor - page : cursor % kBytesPerRow; break;
                case Key::PageDown: cursor = cursor + page <= last ? cursor + page : cursor; break;
                case Key::Home:     cursor = 0; break;
                case Key::End:      cursor = last; break;
                case Key::Tab:
                    pane = pane == Pane::Hex ? Pane::Ascii : pane == Pane::Ascii ? Pane::Asm : Pane::Hex;
                    // The disassembly column needs a decoded instruction to select.
                    if (pane == Pane::Asm && !snapToInstruction(cursor)) pane = Pane::Hex;
                    break;
                case Key::Enter:
                    // Follow a call or jump with a constant target.
                    if (disassembly_)
                        if (auto target = disassembly_->branchTarget(cursor)) {
                            trail.push_back(cursor);
                            cursor = *target;
                        }
                    break;
                case Key::I:
                    if (onIr) {
                        onIr(cursor);
                        resetScreen();  // the handler drew over the screen
                        out << kHideCursor;
                        redraw = false;
                        redrawNow = true;
                    }
                    break;
                case Key::Backspace:
                    // Back to where the last followed branch started.
                    if (!trail.empty()) {
                        cursor = trail.back();
                        trail.pop_back();
                    }
                    break;
                case Key::Escape:
                case Key::Eof:
                    out << kShowCursor;
                    return;
                case Key::Resize:
                case Key::Other:    break;
            }
            // Page / Home / End can land in the middle of an instruction or in undecoded bytes.
            if (pane == Pane::Asm && cursor != beforeCursor) snapToInstruction(cursor);
            if (redrawNow || cursor != beforeCursor || pane != beforePane) break;
        }
    }
}
