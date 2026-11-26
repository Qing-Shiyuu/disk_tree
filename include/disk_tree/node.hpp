#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace disk_tree {

enum class EntryType {
    File,
    Directory,
    Symlink,
    Other,
    Unknown
};

struct Node {
    std::filesystem::path path;
    std::uintmax_t bytes = 0;
    std::vector<std::unique_ptr<Node>> children;
    bool is_completed = false;
    EntryType type = EntryType::Unknown;
};

} // namespace disk_tree
