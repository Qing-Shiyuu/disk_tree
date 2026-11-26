#pragma once

#include "disk_tree/node.hpp"

#include <filesystem>
#include <string>
#include <vector>
#include <system_error>
namespace disk_tree {

struct ScanError {
    std::filesystem::path path;
    std::error_code ec;
    std::string operation;           // Operation that caused the error (e.g., "symlink_status", "file_size", "directory_iterator")
};

struct ScanResult {
    Node node;
    std::vector<ScanError> errors;
};

ScanResult scan_path(const std::filesystem::path& path);
void sort_tree(Node& node);


} // namespace disk_tree
