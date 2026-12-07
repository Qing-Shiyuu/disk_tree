#pragma once

#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

namespace disk_tree {

using NodeId = std::uint32_t;
inline constexpr NodeId kInvalidNode = std::numeric_limits<NodeId>::max();

enum class EntryType : std::uint8_t {
    File,
    Directory,
    Symlink,
    Other,
    Unknown
};

static_assert(sizeof(EntryType) == 1, "EntryType must occupy 1 byte");

// Ordered from largest to smallest alignment to minimize struct padding.
struct Node {
    std::string name;                  // Entry basename only; root name is empty (see DiskTree::root_path).
    std::uintmax_t bytes = 0;          // File size or recursive directory total.
    NodeId parent_id = kInvalidNode;   // Parent index in DiskTree::nodes (kInvalidNode for root).
    std::uint32_t children_offset = 0; // Start index of child slice in DiskTree::children.
    std::uint32_t children_count = 0;  // Number of direct children in DiskTree::children.
    EntryType type = EntryType::Unknown;
    bool is_completed = false;
};

// Flat arena holding all nodes and contiguous child-ID slices.
struct DiskTree {
    std::filesystem::path root_path;
    std::vector<Node> nodes;
    std::vector<NodeId> children;

    bool empty() const {
        return nodes.empty();
    }

    // Reconstruct the full path of a node on demand by walking parent_id links back to root.
    std::filesystem::path full_path(NodeId id) const;
};

} // namespace disk_tree
