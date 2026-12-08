#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Reads and writes php.ini-style files:
//
//   ; comment            (a line starting with ; or #)
//   [section]
//   key = value          ; trailing comment (needs whitespace before the ;)
//   path = "C:\My Files" ; quotes keep spaces, ';' and '"' (escape as \" and \\)
//   debug = On           ; On/Off, true/false, yes/no, 1/0
//
// Keys before the first [section] belong to the section "". Keys are case-sensitive.
// Lines that are not understood are skipped. Comments are not kept when saving.
class IniFile {
public:
    static IniFile parse(const std::string& text);

    // Read a file (UTF-8, optional BOM). A missing or unreadable file gives an empty IniFile.
    static IniFile load(const std::filesystem::path& path);

    std::string toString() const;

    // Write atomically (temp file, then rename); creates missing folders. Returns false on failure.
    bool save(const std::filesystem::path& path) const;

    std::optional<std::string> get(const std::string& section, const std::string& key) const;
    std::string getString(const std::string& section, const std::string& key, const std::string& fallback = {}) const;
    bool getBool(const std::string& section, const std::string& key, bool fallback) const;
    long long getInt(const std::string& section, const std::string& key, long long fallback) const;

    void set(const std::string& section, const std::string& key, const std::string& value);
    void setBool(const std::string& section, const std::string& key, bool value);
    void setInt(const std::string& section, const std::string& key, long long value);

private:
    struct Section {
        std::string name;
        std::vector<std::pair<std::string, std::string>> entries;
    };

    Section* findSection(const std::string& name);
    const Section* findSection(const std::string& name) const;

    std::vector<Section> sections_;  // in file order
};
