#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

// Where a fact came from. Facts from the user always win over automatic ones.
enum class Source { Header, PeEntry, Export, CallXref, PrologueScan, PointerScan, User };

// What a stretch of the image is.
enum class RangeKind { Code, Data, String, JumpTable };

const char* toString(Source s);
const char* toString(RangeKind k);

// The start of a function. Address is an RVA.
struct Function {
    std::uint32_t rva = 0;
    std::string name;  // empty = unnamed (shown as sub_<rva>)
    Source source = Source::User;
};

// A classified stretch [start, end) of the image (RVAs).
struct Range {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    RangeKind kind = RangeKind::Code;
    Source source = Source::User;
};

class PeInfo;

// What has been discovered about one binary: function starts, code/data ranges, labels and notes.
// Only seeds and decisions are kept. Decoded instructions and cross references are derived
// from the bytes and are not stored.
//
// Everything is addressed by RVA so it survives relocation of the image. Saved as a line-based
// text file next to the binary (<binary>.punger):
//
//   punger-analysis 1
//   binary size=123456 hash=00ab12cd34ef5678
//   func  0x1000 src=entry name="_start"
//   range 0x2000 0x2100 data src=user
//   label 0x2200 "error: %s"
//   note  0x1260 "checks magic here"
//
// Unknown lines are ignored when loading, so newer files stay readable.
class Analysis {
public:
    // <binary>.punger
    static std::filesystem::path sidecarPath(const std::filesystem::path& binary);

    // 64-bit FNV-1a over the whole file; nullopt if it cannot be read.
    static std::optional<std::uint64_t> hashFile(const std::filesystem::path& file);

    // Reads a saved analysis. Returns nullopt and fills `error` if the file is missing or damaged.
    static std::optional<Analysis> load(const std::filesystem::path& path, std::string& error);
    static Analysis parse(const std::string& text);

    bool save(const std::filesystem::path& path) const;
    std::string serialize() const;

    // Remember which binary this analysis belongs to (size and hash).
    bool bindTo(const std::filesystem::path& binary);
    // False if `binary` differs from the one this analysis was made for (or none was recorded).
    bool matches(const std::filesystem::path& binary) const;

    // Seeds a fresh analysis from the PE headers: the entry point and every exported function
    // become functions, and each section becomes a code range (executable) or data range.
    // Meant for a new Analysis; on an existing one it only adds, and never overrides user facts.
    void seedFromPe(const PeInfo& pe);

    // --- functions ---
    // Adds or replaces a function start. A non-user fact never replaces a user one (returns false).
    bool addFunction(std::uint32_t rva, Source source, const std::string& name = {});
    bool removeFunction(std::uint32_t rva);
    const Function* functionAt(std::uint32_t rva) const;
    // The function whose start is the greatest one <= rva.
    const Function* functionContaining(std::uint32_t rva) const;
    const std::map<std::uint32_t, Function>& functions() const { return functions_; }

    // --- ranges ---
    // Classifies [start, end). Parts of older ranges it overlaps are cut away. A non-user range
    // that would overlap a user one is refused (returns false).
    bool addRange(std::uint32_t start, std::uint32_t end, RangeKind kind, Source source);
    const Range* rangeAt(std::uint32_t rva) const;
    std::vector<Range> ranges() const;

    // --- labels and notes (empty text removes) ---
    void setLabel(std::uint32_t rva, const std::string& text);
    void setNote(std::uint32_t rva, const std::string& text);
    const std::string* labelAt(std::uint32_t rva) const;
    const std::string* noteAt(std::uint32_t rva) const;

    std::uint64_t imageBase = 0;

private:
    std::uint64_t binarySize_ = 0;
    std::uint64_t binaryHash_ = 0;
    bool bound_ = false;
    std::map<std::uint32_t, Function> functions_;
    std::map<std::uint32_t, Range> ranges_;  // by start, never overlapping
    std::map<std::uint32_t, std::string> labels_;
    std::map<std::uint32_t, std::string> notes_;
};
