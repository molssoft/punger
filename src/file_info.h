#pragma once

#include <filesystem>
#include <string>

// Multi-line, human-readable description of a file: name, folder, size, modified time.
// Says so if the file no longer exists or cannot be read.
std::string describeFile(const std::filesystem::path& path);
