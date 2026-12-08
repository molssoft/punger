#include "drives.h"

#include <cstdio>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {

std::string toUtf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

}  // namespace

std::vector<DriveInfo> listDrives() {
    // Don't pop up "insert a disk" dialogs for empty removable drives.
    const UINT oldMode = SetErrorMode(SEM_FAILCRITICALERRORS);

    std::vector<DriveInfo> drives;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;

        const wchar_t root[] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', 0};
        if (GetDriveTypeW(root) == DRIVE_NO_ROOT_DIR) continue;

        DriveInfo info;
        info.root = toUtf8(root);

        wchar_t label[MAX_PATH + 1] = {};
        if (GetVolumeInformationW(root, label, MAX_PATH + 1, nullptr, nullptr, nullptr, nullptr, 0)) {
            info.label = toUtf8(label);
        }

        ULARGE_INTEGER total = {};
        if (GetDiskFreeSpaceExW(root, nullptr, &total, nullptr)) {
            info.totalBytes = total.QuadPart;
            info.sizeKnown = true;
        }
        drives.push_back(std::move(info));
    }

    SetErrorMode(oldMode);
    return drives;
}

std::string formatSize(unsigned long long bytes) {
    static const char* const units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 5) {
        value /= 1024.0;
        ++unit;
    }
    char buf[32];
    if (unit == 0) {
        std::snprintf(buf, sizeof buf, "%llu B", bytes);
    } else {
        std::snprintf(buf, sizeof buf, "%.1f %s", value, units[unit]);
    }
    return buf;
}
