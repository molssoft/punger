#include "file_info.h"

#include <chrono>
#include <ctime>
#include <system_error>

#include "drives.h"  // formatSize

namespace fs = std::filesystem;

namespace {

std::string toUtf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string formatTime(const fs::file_time_type& t) {
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
    const std::time_t tt = std::chrono::system_clock::to_time_t(sys);
    std::tm tm{};
    if (localtime_s(&tm, &tt) != 0) return "unknown";
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}

}  // namespace

std::string describeFile(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        return "File not found:\n" + toUtf8(path);
    }

    std::string text;
    text += "Name:      " + toUtf8(path.filename()) + "\n";
    text += "Folder:    " + toUtf8(path.parent_path()) + "\n";

    const auto bytes = fs::file_size(path, ec);
    text += "Size:      " + (ec ? std::string("unknown")
                                : formatSize(bytes) + " (" + std::to_string(bytes) + " bytes)") + "\n";

    const auto time = fs::last_write_time(path, ec);
    text += "Modified:  " + (ec ? std::string("unknown") : formatTime(time)) + "\n";
    return text;
}
