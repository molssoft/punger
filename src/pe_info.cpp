#include "pe_info.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr std::uint16_t kMagicPe32 = 0x10B;
constexpr std::uint16_t kMagicPe32Plus = 0x20B;
constexpr std::uint16_t kCharacteristicDll = 0x2000;
constexpr unsigned kDirExport = 0;
constexpr unsigned kDirImport = 1;
constexpr unsigned kDirClr = 14;
constexpr unsigned kMaxImportDescriptors = 4096;  // guards against corrupt files
constexpr std::uint32_t kMaxEntries = 200000;

struct Section {
    std::uint32_t virtualAddress, virtualSize, rawSize, rawOffset;
    std::string name;
};

// Bounds-checked little-endian reads over the file contents.
// Any out-of-range read throws, which read() turns into an error message.
class Bytes {
public:
    explicit Bytes(std::vector<unsigned char> data) : data_(std::move(data)) {}

    std::size_t size() const { return data_.size(); }

    std::uint16_t u16(std::size_t off) const { return static_cast<std::uint16_t>(get(off, 2)); }
    std::uint32_t u32(std::size_t off) const { return static_cast<std::uint32_t>(get(off, 4)); }
    std::uint64_t u64(std::size_t off) const { return get(off, 8); }

    // NUL-terminated ASCII string, capped so a corrupt file cannot make it run away.
    std::string cstr(std::size_t off) const {
        std::string s;
        while (s.size() < 256) {
            check(off, 1);
            const char c = static_cast<char>(data_[off++]);
            if (c == '\0') break;
            s += c;
        }
        return s;
    }

private:
    void check(std::size_t off, std::size_t len) const {
        if (off > data_.size() || len > data_.size() - off) throw std::out_of_range("truncated");
    }
    std::uint64_t get(std::size_t off, std::size_t len) const {
        check(off, len);
        std::uint64_t v = 0;
        for (std::size_t i = len; i-- > 0;) v = (v << 8) | data_[off + i];
        return v;
    }

    std::vector<unsigned char> data_;
};

// Translate a relative virtual address into a file offset using the section table.
std::size_t rvaToOffset(const std::vector<Section>& sections, std::uint32_t rva) {
    for (const Section& s : sections) {
        const std::uint32_t span = s.virtualSize > s.rawSize ? s.virtualSize : s.rawSize;
        if (rva >= s.virtualAddress && rva - s.virtualAddress < span) {
            return static_cast<std::size_t>(s.rawOffset) + (rva - s.virtualAddress);
        }
    }
    throw std::out_of_range("bad rva");
}

std::string hex(std::uint64_t v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "0x%llX", static_cast<unsigned long long>(v));
    return buf;
}

std::string formatTimestamp(std::uint32_t t) {
    if (t == 0) return "none";
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    if (gmtime_s(&tm, &tt) != 0) return "unknown";
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S UTC", &tm);
    return buf;
}

// 8-byte section name field, not necessarily NUL-terminated.
std::string sectionName(const Bytes& b, std::size_t off) {
    std::string n;
    for (std::size_t i = 0; i < 8; ++i) {
        const char c = static_cast<char>(b.u16(off + i) & 0xFF);
        if (c == '\0') break;
        n += c;
    }
    return n;
}

}  // namespace

std::optional<PeInfo> PeInfo::read(const fs::path& path, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "Cannot open the file.";
        return std::nullopt;
    }
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const Bytes b(std::move(data));

    try {
        if (b.size() < 0x40 || b.u16(0) != 0x5A4D) {  // "MZ"
            error = "Not a Windows executable (no MZ header).";
            return std::nullopt;
        }
        const std::size_t pe = b.u32(0x3C);
        if (b.u32(pe) != 0x00004550) {  // "PE\0\0"
            error = "Not a Windows executable (no PE signature).";
            return std::nullopt;
        }

        PeInfo info;
        const std::size_t coff = pe + 4;
        info.machine_ = b.u16(coff);
        info.sectionCount_ = b.u16(coff + 2);
        info.timestamp_ = b.u32(coff + 4);
        const std::size_t optSize = b.u16(coff + 16);
        info.isDll_ = (b.u16(coff + 18) & kCharacteristicDll) != 0;

        const std::size_t opt = coff + 20;
        const std::uint16_t magic = b.u16(opt);
        if (magic != kMagicPe32 && magic != kMagicPe32Plus) {
            error = "Unknown optional header format.";
            return std::nullopt;
        }
        info.is64Bit_ = (magic == kMagicPe32Plus);
        info.entryPointRva_ = b.u32(opt + 16);
        info.imageBase_ = info.is64Bit_ ? b.u64(opt + 24) : b.u32(opt + 28);
        info.subsystem_ = b.u16(opt + 68);

        const std::size_t dirCountOff = opt + (info.is64Bit_ ? 108 : 92);
        const std::size_t dirs = dirCountOff + 4;
        const std::uint32_t dirCount = b.u32(dirCountOff);

        std::vector<Section> sections;
        const std::size_t table = opt + optSize;
        for (unsigned i = 0; i < info.sectionCount_; ++i) {
            const std::size_t s = table + i * 40;
            sections.push_back({b.u32(s + 12), b.u32(s + 8), b.u32(s + 16), b.u32(s + 20), sectionName(b, s)});
            info.sections_.push_back({sectionName(b, s), b.u32(s + 12), b.u32(s + 8), b.u32(s + 20), b.u32(s + 16),
                                      b.u32(s + 36)});
        }

        auto dirRva = [&](unsigned index) -> std::uint32_t {
            return index < dirCount ? b.u32(dirs + index * 8) : 0;
        };

        info.isManaged_ = dirRva(kDirClr) != 0;

        if (info.entryPointRva_) {
            for (const Section& sec : sections) {
                const std::uint32_t span = sec.virtualSize > sec.rawSize ? sec.virtualSize : sec.rawSize;
                if (info.entryPointRva_ >= sec.virtualAddress && info.entryPointRva_ - sec.virtualAddress < span) {
                    info.entrySection_ = sec.name;
                    info.entryFileOffset_ = static_cast<std::uint64_t>(sec.rawOffset) + (info.entryPointRva_ - sec.virtualAddress);
                    break;
                }
            }
        }

        // Data after the headers is best effort: a damaged directory should not hide the basics.
        try {
            if (const std::uint32_t rva = dirRva(kDirExport)) {
                const std::uint32_t dirSize = b.u32(dirs + kDirExport * 8 + 4);
                const std::size_t e = rvaToOffset(sections, rva);
                const std::uint32_t base = b.u32(e + 16);
                info.exportedFunctionCount_ = b.u32(e + 20);
                info.exportedNameCount_ = b.u32(e + 24);
                if (const std::uint32_t nameRva = b.u32(e + 12)) {
                    info.exportDllName_ = b.cstr(rvaToOffset(sections, nameRva));
                }

                try {
                    const std::uint32_t count = std::min(info.exportedFunctionCount_, kMaxEntries);
                    const std::uint32_t nameCount = std::min(info.exportedNameCount_, kMaxEntries);
                    const std::size_t funcs = rvaToOffset(sections, b.u32(e + 28));
                    std::vector<std::string> names(count);  // by function index
                    if (nameCount > 0) {
                        const std::size_t nameTable = rvaToOffset(sections, b.u32(e + 32));
                        const std::size_t ordTable = rvaToOffset(sections, b.u32(e + 36));
                        for (std::uint32_t n = 0; n < nameCount; ++n) {
                            const std::uint16_t idx = b.u16(ordTable + n * 2);
                            if (idx < count) names[idx] = b.cstr(rvaToOffset(sections, b.u32(nameTable + n * 4)));
                        }
                    }
                    for (std::uint32_t n = 0; n < count; ++n) {
                        const std::uint32_t fn = b.u32(funcs + n * 4);
                        if (fn == 0) continue;  // unused ordinal slot
                        ExportedFunction ex;
                        ex.ordinal = base + n;
                        ex.name = std::move(names[n]);
                        if (fn >= rva && fn - rva < dirSize) {  // points inside the export table: a forwarder
                            ex.forwarder = b.cstr(rvaToOffset(sections, fn));
                        } else {
                            ex.rva = fn;
                        }
                        info.exports_.push_back(std::move(ex));
                    }
                } catch (const std::out_of_range&) {
                }
            }

            if (const std::uint32_t rva = dirRva(kDirImport)) {
                try {
                    const std::size_t i = rvaToOffset(sections, rva);
                    const std::size_t thunkSize = info.is64Bit_ ? 8 : 4;
                    const std::uint64_t ordinalFlag = info.is64Bit_ ? (1ULL << 63) : (1ULL << 31);
                    for (unsigned n = 0; n < kMaxImportDescriptors; ++n) {
                        const std::size_t d = i + n * 20;
                        const std::uint32_t nameRva = b.u32(d + 12);
                        if (nameRva == 0) break;  // terminator
                        ++info.importedDllCount_;

                        const std::string dll = b.cstr(rvaToOffset(sections, nameRva));
                        // The lookup table keeps the names even after the loader overwrites the address table.
                        const std::uint32_t lookup = b.u32(d) != 0 ? b.u32(d) : b.u32(d + 16);
                        if (lookup == 0) continue;
                        std::size_t t = rvaToOffset(sections, lookup);
                        for (; info.imports_.size() < kMaxEntries; t += thunkSize) {
                            const std::uint64_t entry = info.is64Bit_ ? b.u64(t) : b.u32(t);
                            if (entry == 0) break;
                            ImportedFunction fn;
                            fn.dll = dll;
                            if (entry & ordinalFlag) {
                                fn.ordinal = static_cast<unsigned>(entry & 0xFFFF);
                            } else {
                                // IMAGE_IMPORT_BY_NAME: a 2-byte hint, then the name.
                                fn.name = b.cstr(rvaToOffset(sections, static_cast<std::uint32_t>(entry)) + 2);
                            }
                            info.imports_.push_back(std::move(fn));
                        }
                    }
                } catch (const std::out_of_range&) {
                }
            }
        } catch (const std::out_of_range&) {
        }

        return info;
    } catch (const std::out_of_range&) {
        error = "The file is truncated or its headers are damaged.";
        return std::nullopt;
    }
}

std::string SectionInfo::flags() const {
    std::string f;
    f += (characteristics & 0x40000000) ? 'R' : '-';
    f += (characteristics & 0x80000000) ? 'W' : '-';
    f += (characteristics & 0x20000000) ? 'X' : '-';
    if (characteristics & 0x00000020) f += " code";
    if (characteristics & 0x00000040) f += " initialized data";
    if (characteristics & 0x00000080) f += " uninitialized data";
    return f;
}

std::string PeInfo::machineName() const {
    switch (machine_) {
        case 0x014C: return "x86 (32-bit)";
        case 0x8664: return "x64";
        case 0x01C4: return "ARM (32-bit)";
        case 0xAA64: return "ARM64";
        case 0x0200: return "Itanium";
        default: return "unknown (" + hex(machine_) + ")";
    }
}

std::string PeInfo::subsystemName() const {
    switch (subsystem_) {
        case 1: return "Native";
        case 2: return "Windows GUI";
        case 3: return "Windows console";
        case 9: return "Windows CE";
        case 10: return "EFI application";
        default: return subsystem_ == 0 ? "unknown" : "other (" + std::to_string(subsystem_) + ")";
    }
}

std::string PeInfo::describe() const {
    std::string t;
    t += std::string("Type:         ") + (isDll_ ? "DLL" : "EXE") + (isManaged_ ? " (.NET managed)" : "") + "\n";
    t += "Machine:      " + machineName() + (is64Bit_ ? ", PE32+" : ", PE32") + "\n";
    t += "Subsystem:    " + subsystemName() + "\n";
    t += "Built:        " + formatTimestamp(timestamp_) + "\n";
    t += "Image base:   " + hex(imageBase_) + "\n";
    if (entryPointRva_) {
        t += "Entry point:  RVA " + hex(entryPointRva_) + ", VA " + hex(imageBase_ + entryPointRva_);
        if (!entrySection_.empty()) t += ", section " + entrySection_ + ", file offset " + hex(entryFileOffset_);
        t += "\n";
    } else {
        t += "Entry point:  none\n";
    }
    t += "Sections:     " + std::to_string(sectionCount_) + "\n";
    t += "Imports:      " + std::to_string(importedDllCount_) + " DLLs\n";
    t += "Exports:      " + std::to_string(exportedFunctionCount_) + " functions (" +
         std::to_string(exportedNameCount_) + " named)";
    if (!exportDllName_.empty()) t += ", internal name " + exportDllName_;
    t += "\n";
    return t;
}

std::optional<std::uint32_t> PeInfo::fileOffsetToRva(std::uint64_t offset) const {
    for (const SectionInfo& s : sections_) {
        if (offset >= s.rawOffset && offset - s.rawOffset < s.rawSize) {
            return static_cast<std::uint32_t>(s.virtualAddress + (offset - s.rawOffset));
        }
    }
    return std::nullopt;
}

std::optional<std::uint64_t> PeInfo::rvaToFileOffset(std::uint32_t rva) const {
    for (const SectionInfo& s : sections_) {
        if (rva >= s.virtualAddress && rva - s.virtualAddress < s.rawSize) {
            return static_cast<std::uint64_t>(s.rawOffset) + (rva - s.virtualAddress);
        }
    }
    return std::nullopt;
}
