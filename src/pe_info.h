#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// One function imported from another DLL.
struct ImportedFunction {
    std::string dll;
    std::string name;       // empty if imported by ordinal
    unsigned ordinal = 0;   // only meaningful when name is empty
};

// One entry of the export table.
struct ExportedFunction {
    unsigned ordinal = 0;
    std::string name;       // empty if exported by ordinal only
    std::uint32_t rva = 0;  // 0 for forwarders
    std::string forwarder;  // "OTHER.Function" if this export is forwarded to another DLL
};

// One entry of the section table.
struct SectionInfo {
    std::string name;
    std::uint32_t virtualAddress = 0;  // RVA
    std::uint32_t virtualSize = 0;
    std::uint32_t rawOffset = 0;       // file offset
    std::uint32_t rawSize = 0;
    std::uint32_t characteristics = 0;

    std::string flags() const;  // e.g. "R-X" plus "code" / "data" markers
};

// General facts about a Windows PE file (.exe / .dll), read straight from its headers.
// The file is never loaded or executed.
class PeInfo {
public:
    // Parses the file. Returns nullopt and fills `error` if it cannot be read or is not a valid PE file.
    static std::optional<PeInfo> read(const std::filesystem::path& path, std::string& error);

    bool isDll() const { return isDll_; }
    bool is64Bit() const { return is64Bit_; }
    bool isManaged() const { return isManaged_; }  // has a .NET (CLR) header
    std::uint16_t machine() const { return machine_; }
    std::uint16_t subsystem() const { return subsystem_; }
    std::uint32_t timestamp() const { return timestamp_; }  // seconds since 1970 (UTC); not reliable for reproducible builds
    std::uint32_t entryPointRva() const { return entryPointRva_; }
    std::uint64_t entryPointVa() const { return imageBase_ + entryPointRva_; }
    const std::string& entryPointSection() const { return entrySection_; }  // empty if not in a section
    std::uint64_t entryPointFileOffset() const { return entryFileOffset_; }
    std::uint64_t imageBase() const { return imageBase_; }
    unsigned sectionCount() const { return sectionCount_; }
    unsigned importedDllCount() const { return importedDllCount_; }
    unsigned exportedFunctionCount() const { return exportedFunctionCount_; }
    unsigned exportedNameCount() const { return exportedNameCount_; }
    const std::string& exportDllName() const { return exportDllName_; }  // internal name, may be empty

    // Every function the file imports / exports (the normal tables only, not delay-load imports).
    const std::vector<ImportedFunction>& imports() const { return imports_; }
    const std::vector<ExportedFunction>& exports() const { return exports_; }
    const std::vector<SectionInfo>& sections() const { return sections_; }

    // File offset of an RVA, or nullopt if it is not backed by data in the file (e.g. zero-fill of a section).
    std::optional<std::uint64_t> rvaToFileOffset(std::uint32_t rva) const;
    // The reverse: the RVA of a file offset, or nullopt if it is outside every section's data.
    std::optional<std::uint32_t> fileOffsetToRva(std::uint64_t offset) const;

    std::string machineName() const;
    std::string subsystemName() const;

    // Multi-line, human-readable summary.
    std::string describe() const;

private:
    PeInfo() = default;

    bool isDll_ = false;
    bool is64Bit_ = false;
    bool isManaged_ = false;
    std::uint16_t machine_ = 0;
    std::uint16_t subsystem_ = 0;
    std::uint32_t timestamp_ = 0;
    std::uint32_t entryPointRva_ = 0;
    std::uint64_t imageBase_ = 0;
    std::string entrySection_;
    std::uint64_t entryFileOffset_ = 0;
    unsigned sectionCount_ = 0;
    unsigned importedDllCount_ = 0;
    unsigned exportedFunctionCount_ = 0;
    unsigned exportedNameCount_ = 0;
    std::string exportDllName_;
    std::vector<ImportedFunction> imports_;
    std::vector<ExportedFunction> exports_;
    std::vector<SectionInfo> sections_;
};
