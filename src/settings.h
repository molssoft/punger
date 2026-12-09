#pragma once

#include <filesystem>

#include "ini_file.h"

// The application's saved settings, stored as an ini file
// (default: %APPDATA%\punger\punger.ini).
//
//   [browser]
//   last_folder = C:\Data\binaries
//   selected_file = C:\Data\binaries\app.exe
//
// Missing or damaged files give the defaults. Entries this version doesn't know
// about are kept when saving.
class Settings {
public:
    static std::filesystem::path defaultPath();

    static Settings load(const std::filesystem::path& path = defaultPath());

    // Write the settings back to the file they were loaded from.
    bool save();

    // Last folder a file was picked from (empty if none yet).
    std::filesystem::path lastFolder;

    // File chosen with "Open binary" (empty if none yet).
    std::filesystem::path selectedFile;

private:
    std::filesystem::path path_;
    IniFile ini_;
};
