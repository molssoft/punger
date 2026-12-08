#pragma once

#include <string>
#include <vector>

struct DriveInfo {
    std::string root;   // e.g. "C:\"
    std::string label;  // volume label, may be empty
    unsigned long long totalBytes = 0;
    bool sizeKnown = false;  // false for e.g. an empty card reader
};

// All drives the system knows about, in letter order. Windows only.
std::vector<DriveInfo> listDrives();

// "476.9 GB", "512 B", ...
std::string formatSize(unsigned long long bytes);
