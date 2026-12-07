#include "disk_tree/scanner.hpp"
#include <algorithm>
#include <cstddef>
#include <string_view>
#include <system_error>
#include <utility>
#if !defined(_WIN32) && !defined(DISK_TREE_USE_STD_FS)
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#endif


namespace disk_tree {

namespace{
        
namespace fs = std::filesystem;

// Append a new node to the arena and return its stable NodeId (index in nodes).
// Note: push_back() may reallocate disk_tree.nodes, invalidating any prior Node&.
NodeId add_node(
    DiskTree& disk_tree,
    NodeId parent_id,
    std::string name,
    EntryType type,
    std::uintmax_t bytes = 0,
    bool is_completed = false
) {
    const NodeId node_id = static_cast<NodeId>(disk_tree.nodes.size());
    Node node;
    node.name = std::move(name);
    node.bytes = bytes;
    node.parent_id = parent_id;
    node.type = type;
    node.is_completed = is_completed;
    disk_tree.nodes.push_back(std::move(node));
    return node_id;
}

void report_error(
    DiskTree& disk_tree,
    NodeId node_id,
    std::vector<ScanError>& errors,
    const std::filesystem::path& path,
    const std::error_code& ec,
    const std::string& operation
) {
    errors.push_back({path, ec, operation});
    disk_tree.nodes[node_id].is_completed = false;
}

#if !defined(_WIN32) && !defined(DISK_TREE_USE_STD_FS)
// ============================================================================
// POSIX fast-path scanner (macOS / Linux)
// Uses readdir() d_type to avoid stat() on directories and symlinks, and
// fstatat() relative to the open directory fd to avoid repeated path walks.
// ============================================================================

std::error_code make_errno_ec(int err) {
    return std::error_code(err, std::generic_category());
}

std::uintmax_t safe_st_size(const struct stat& st) {
    return st.st_size >= 0 ? static_cast<std::uintmax_t>(st.st_size) : 0;
}

// RAII wrapper around POSIX DIR* to guarantee closedir() on all exit paths.
class DirHandle {
public:
    explicit DirHandle(DIR* dir) : dir_(dir) {}
    ~DirHandle() {
        if (dir_ != nullptr) {
            ::closedir(dir_);
        }
    }
    DirHandle(const DirHandle&) = delete;
    DirHandle& operator=(const DirHandle&) = delete;

    DIR* get() const { return dir_; }
    explicit operator bool() const { return dir_ != nullptr; }

private:
    DIR* dir_;
};

void scan_directory_posix(
    DiskTree& disk_tree,
    NodeId dir_id,
    const fs::path& dir_path,
    std::vector<ScanError>& errors
) {
    std::uintmax_t total_bytes = 0;
    bool all_ok = true;

    // Append all direct children contiguously to disk_tree.children before recursing.
    // No other directory writes to disk_tree.children while this readdir() loop runs.
    const std::uint32_t children_offset = static_cast<std::uint32_t>(disk_tree.children.size());

    {
        DirHandle dir(::opendir(dir_path.c_str()));
        if (!dir) {
            const int err = errno;
            report_error(disk_tree, dir_id, errors, dir_path, make_errno_ec(err), "open_directory");
            return;
        }

        const int dir_fd = ::dirfd(dir.get());

        while (true) {
            // Reset errno before readdir() to distinguish end-of-stream from I/O errors.
            errno = 0;
            struct dirent* ent = ::readdir(dir.get());
            if (ent == nullptr) {
                if (errno != 0) {
                    const int err = errno;
                    report_error(disk_tree, dir_id, errors, dir_path, make_errno_ec(err), "read_directory");
                    all_ok = false;
                }
                break;
            }

            const char* name = ent->d_name;
            if (std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) {
                continue;
            }

            if (ent->d_type == DT_LNK) {
                // Symlinks are skipped by policy (avoid cycles and double counting).
                const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::Symlink, 0, true);
                disk_tree.children.push_back(child_id);
            } else if (ent->d_type == DT_DIR) {
                // Register subdirectory placeholder now; recurse after DirHandle closes.
                const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::Directory, 0, false);
                disk_tree.children.push_back(child_id);
            } else if (ent->d_type == DT_REG) {
                struct stat st {};
                if (::fstatat(dir_fd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                    const int err = errno;
                    const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::File, 0, false);
                    report_error(disk_tree, child_id, errors, dir_path / name, make_errno_ec(err), "fstatat");
                    disk_tree.children.push_back(child_id);
                    all_ok = false;
                } else {
                    const std::uintmax_t file_size = safe_st_size(st);
                    const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::File, file_size, true);
                    disk_tree.children.push_back(child_id);
                    total_bytes += file_size;
                }
            } else if (ent->d_type == DT_UNKNOWN) {
                // Fallback for filesystems that do not populate d_type.
                struct stat st {};
                if (::fstatat(dir_fd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                    const int err = errno;
                    const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::Unknown, 0, false);
                    report_error(disk_tree, child_id, errors, dir_path / name, make_errno_ec(err), "fstatat");
                    disk_tree.children.push_back(child_id);
                    all_ok = false;
                } else if (S_ISLNK(st.st_mode)) {
                    const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::Symlink, 0, true);
                    disk_tree.children.push_back(child_id);
                } else if (S_ISDIR(st.st_mode)) {
                    const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::Directory, 0, false);
                    disk_tree.children.push_back(child_id);
                } else if (S_ISREG(st.st_mode)) {
                    const std::uintmax_t file_size = safe_st_size(st);
                    const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::File, file_size, true);
                    disk_tree.children.push_back(child_id);
                    total_bytes += file_size;
                } else {
                    const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::Other, 0, true);
                    disk_tree.children.push_back(child_id);
                }
            } else {
                // Known non-regular special entries (FIFO, socket, device) need no stat().
                const NodeId child_id = add_node(disk_tree, dir_id, name, EntryType::Other, 0, true);
                disk_tree.children.push_back(child_id);
            }
        }
    } // DirHandle closes the directory fd here before recursing into subdirectories.

    const std::uint32_t children_count =
        static_cast<std::uint32_t>(disk_tree.children.size()) - children_offset;
    disk_tree.nodes[dir_id].children_offset = children_offset;
    disk_tree.nodes[dir_id].children_count = children_count;

    // Recurse into direct subdirectories. Always index by offset + i and NodeId because
    // recursive scans may reallocate both disk_tree.children and disk_tree.nodes.
    for (std::uint32_t i = 0; i < children_count; ++i) {
        const NodeId child_id = disk_tree.children[children_offset + i];
        if (disk_tree.nodes[child_id].type != EntryType::Directory) {
            continue;
        }

        const fs::path subdir_path = dir_path / disk_tree.nodes[child_id].name;
        scan_directory_posix(disk_tree, child_id, subdir_path, errors);
        total_bytes += disk_tree.nodes[child_id].bytes;
        if (!disk_tree.nodes[child_id].is_completed) {
            all_ok = false;
        }
    }

    disk_tree.nodes[dir_id].bytes = total_bytes;
    disk_tree.nodes[dir_id].is_completed = all_ok;
}

// Entry point for POSIX scan: single lstat() retrieves both entry type and file size.
void scan_root_posix(
    DiskTree& disk_tree,
    const fs::path& path,
    std::vector<ScanError>& errors
){
    const NodeId root_id = add_node(disk_tree, kInvalidNode, "", EntryType::Unknown);

    struct stat st {};
    if(::lstat(path.c_str(), &st) != 0){
        const int err = errno;
        report_error(disk_tree, root_id, errors, path, make_errno_ec(err), "lstat");
        return;
    }

    if(S_ISLNK(st.st_mode)){
        disk_tree.nodes[root_id].type = EntryType::Symlink;
        disk_tree.nodes[root_id].is_completed = true;
    } else if(S_ISDIR(st.st_mode)){
        disk_tree.nodes[root_id].type = EntryType::Directory;
        scan_directory_posix(disk_tree, root_id, path, errors);
    } else if(S_ISREG(st.st_mode)){
        disk_tree.nodes[root_id].type = EntryType::File;
        disk_tree.nodes[root_id].bytes = safe_st_size(st);
        disk_tree.nodes[root_id].is_completed = true;
    } else {
        disk_tree.nodes[root_id].type = EntryType::Other;
        disk_tree.nodes[root_id].is_completed = true;
    }
}


#else

void scan_entry_std_fs(
    DiskTree& disk_tree,
    NodeId node_id,
    const fs::path& path,
    std::vector<ScanError>& errors
) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(path, ec);
    if (ec) {
        report_error(disk_tree, node_id, errors, path, ec, "symlink_status");
        return;
    }

    if (fs::is_symlink(st)) {
        disk_tree.nodes[node_id].type = EntryType::Symlink;
        disk_tree.nodes[node_id].is_completed = true;
    } else if (fs::is_regular_file(st)) {
        disk_tree.nodes[node_id].type = EntryType::File;
        const auto file_size = fs::file_size(path, ec);
        if (ec) {
            report_error(disk_tree, node_id, errors, path, ec, "file_size");
            return;
        }
        disk_tree.nodes[node_id].bytes = file_size;
        disk_tree.nodes[node_id].is_completed = true;
    } else if (fs::is_directory(st)) {
        disk_tree.nodes[node_id].type = EntryType::Directory;

        fs::directory_iterator it(path, ec);
        if (ec) {
            report_error(disk_tree, node_id, errors, path, ec, "open_directory");
            return;
        }

        std::uintmax_t total_bytes = 0;
        bool all_ok = true;
        // Collect direct child IDs locally while recursing so this directory's
        // slice can be appended contiguously to disk_tree.children afterward.
        std::vector<NodeId> local_children;
        const fs::directory_iterator end;

        while (it != end) {
            const fs::path child_path = it->path();
            const NodeId child_id = add_node(
                disk_tree, node_id, child_path.filename().string(), EntryType::Unknown
            );

            scan_entry_std_fs(disk_tree, child_id, child_path, errors);
            total_bytes += disk_tree.nodes[child_id].bytes;
            if (!disk_tree.nodes[child_id].is_completed) {
                all_ok = false;
            }
            local_children.push_back(child_id);

            it.increment(ec);
            if (ec) {
                report_error(disk_tree, node_id, errors, path, ec, "read_directory");
                all_ok = false;
                break;
            }
        }

        const std::uint32_t offset = static_cast<std::uint32_t>(disk_tree.children.size());
        disk_tree.children.insert(
            disk_tree.children.end(), local_children.begin(), local_children.end()
        );
        disk_tree.nodes[node_id].children_offset = offset;
        disk_tree.nodes[node_id].children_count = static_cast<std::uint32_t>(local_children.size());
        disk_tree.nodes[node_id].bytes = total_bytes;
        disk_tree.nodes[node_id].is_completed = all_ok;
    } else {
        disk_tree.nodes[node_id].type = EntryType::Other;
        disk_tree.nodes[node_id].is_completed = true;
    }
}

#endif

} // namespace

std::filesystem::path DiskTree::full_path(NodeId id) const {
    if (id >= nodes.size()){
        return {};
    }

    std::vector<std::string_view> parts;
    NodeId cur = id;
    while (cur != kInvalidNode && nodes[cur].parent_id != kInvalidNode) {
        parts.push_back(nodes[cur].name);
        cur = nodes[cur].parent_id;
    }

    fs::path result = root_path;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        result /= *it;
    }

    return result;
 }

 ScanResult scan_path(const fs::path& path) {
    DiskTree disk_tree;
    disk_tree.root_path = path;
    std::vector<ScanError> errors;
#if !defined(_WIN32) && !defined(DISK_TREE_USE_STD_FS)
    scan_root_posix(disk_tree, path, errors);
#else
    const NodeId root_id = add_node(disk_tree, kInvalidNode, "", EntryType::Unknown);
    scan_entry_std_fs(disk_tree, root_id, path, errors);
#endif
    return {std::move(disk_tree), std::move(errors)};
}

void sort_tree(DiskTree& disk_tree) {
    // Each directory owns a disjoint slice in disk_tree.children, so a single flat loop suffices.
    for (const Node& node : disk_tree.nodes) {
        if (node.children_count <= 1) {
            continue;
        }
        auto begin = disk_tree.children.begin() + static_cast<std::ptrdiff_t>(node.children_offset);
        auto end = begin + static_cast<std::ptrdiff_t>(node.children_count);
        std::sort(begin, end, [&disk_tree](NodeId a, NodeId b) {
            const Node& na = disk_tree.nodes[a];
            const Node& nb = disk_tree.nodes[b];
            if (na.bytes != nb.bytes) {
                return na.bytes > nb.bytes;
            }
            return na.name < nb.name;
        });
    }
}

} // namespace disk_tree
