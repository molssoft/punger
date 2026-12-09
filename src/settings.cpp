#include "settings.h"

#include <cstdlib>
#include <string>

namespace fs = std::filesystem;

namespace {

constexpr const char* kBrowser = "browser";
constexpr const char* kLastFolder = "last_folder";
constexpr const char* kSelectedFile = "selected_file";

std::string toUtf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

fs::path fromUtf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

}  // namespace

fs::path Settings::defaultPath() {
    char* appData = nullptr;
    std::size_t len = 0;
    fs::path base;
    if (_dupenv_s(&appData, &len, "APPDATA") == 0 && appData) base = appData;
    std::free(appData);
    if (base.empty()) base = fs::current_path();  // no %APPDATA%: keep it next to us
    return base / "punger" / "punger.ini";
}

Settings Settings::load(const fs::path& path) {
    Settings s;
    s.path_ = path;
    s.ini_ = IniFile::load(path);

    const std::string folder = s.ini_.getString(kBrowser, kLastFolder);
    if (!folder.empty()) s.lastFolder = fromUtf8(folder);

    const std::string file = s.ini_.getString(kBrowser, kSelectedFile);
    if (!file.empty()) s.selectedFile = fromUtf8(file);
    return s;
}

bool Settings::save() {
    if (!lastFolder.empty()) ini_.set(kBrowser, kLastFolder, toUtf8(lastFolder));
    if (!selectedFile.empty()) ini_.set(kBrowser, kSelectedFile, toUtf8(selectedFile));
    return ini_.save(path_);
}
