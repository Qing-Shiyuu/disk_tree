#include "disk_tree/scanner.hpp"

#include <algorithm>
#include <memory>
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

namespace {

namespace fs = std::filesystem;

void report_error(
    Node& node,
    std::vector<ScanError>& errors,
    const fs::path& path,
    const std::error_code& ec,
    const std::string& operation
) {
    errors.push_back({path, ec, operation});
    node.is_completed = false;
}

#if !defined(_WIN32) && !defined(DISK_TREE_USE_STD_FS)

// ============================================================================
// POSIX fast-path scanner (macOS / Linux)
// Uses readdir() d_type to avoid stat() on directories and symlinks, and
// fstatat() relative to the open directory fd to avoid repeated path walks.
// ============================================================================

std::error_code make_errno_ec(int err) {
    return std::error_code(err, std::system_category());
}

std::uintmax_t safe_stat_size(const struct stat& st) {
    return st.st_size > 0 ? static_cast<std::uintmax_t>(st.st_size) : 0;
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

Node scan_directory_posix(const fs::path& dir_path, std::vector<ScanError>& errors) {
    Node node;
    node.path = dir_path;
    node.type = EntryType::Directory;

    bool all_ok = true;
    // Collect child directories first so the current DIR* handle can be closed
    // before recursing, keeping at most one open directory fd per call stack.
    std::vector<fs::path> subdirs;

    {
        DirHandle dir(::opendir(dir_path.c_str()));
        if (!dir) {
            const int err = errno;
            report_error(node, errors, dir_path, make_errno_ec(err), "open_directory");
            return node;
        }

        const int dir_fd = ::dirfd(dir.get());

        while (true) {
            // Reset errno before readdir() to distinguish end-of-stream from I/O errors.
            errno = 0;
            struct dirent* ent = ::readdir(dir.get());
            if (ent == nullptr) {
                if (errno != 0) {
                    const int err = errno;
                    report_error(node, errors, dir_path, make_errno_ec(err), "read_directory");
                    all_ok = false;
                }
                break;
            }

            const char* name = ent->d_name;
            if (std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) {
                continue;
            }

            const fs::path child_path = dir_path / name;

            if (ent->d_type == DT_LNK) {
                // Symlinks are skipped by policy (avoid cycles and double counting).
                auto child = std::make_unique<Node>();
                child->path = child_path;
                child->type = EntryType::Symlink;
                child->is_completed = true;
                node.children.push_back(std::move(child));
            } else if (ent->d_type == DT_DIR) {
                subdirs.push_back(child_path);
            } else if (ent->d_type == DT_REG) {
                auto child = std::make_unique<Node>();
                child->path = child_path;
                child->type = EntryType::File;

                struct stat st {};
                if (::fstatat(dir_fd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                    const int err = errno;
                    report_error(*child, errors, child_path, make_errno_ec(err), "fstatat");
                    all_ok = false;
                } else {
                    child->bytes = safe_stat_size(st);
                    child->is_completed = true;
                    node.bytes += child->bytes;
                }
                node.children.push_back(std::move(child));
            } else if (ent->d_type == DT_UNKNOWN) {
                // Fallback for filesystems that do not populate d_type.
                struct stat st {};
                if (::fstatat(dir_fd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                    const int err = errno;
                    auto child = std::make_unique<Node>();
                    child->path = child_path;
                    report_error(*child, errors, child_path, make_errno_ec(err), "fstatat");
                    all_ok = false;
                    node.children.push_back(std::move(child));
                } else if (S_ISLNK(st.st_mode)) {
                    auto child = std::make_unique<Node>();
                    child->path = child_path;
                    child->type = EntryType::Symlink;
                    child->is_completed = true;
                    node.children.push_back(std::move(child));
                } else if (S_ISDIR(st.st_mode)) {
                    subdirs.push_back(child_path);
                } else if (S_ISREG(st.st_mode)) {
                    auto child = std::make_unique<Node>();
                    child->path = child_path;
                    child->type = EntryType::File;
                    child->bytes = safe_stat_size(st);
                    child->is_completed = true;
                    node.bytes += child->bytes;
                    node.children.push_back(std::move(child));
                } else {
                    auto child = std::make_unique<Node>();
                    child->path = child_path;
                    child->type = EntryType::Other;
                    child->is_completed = true;
                    node.children.push_back(std::move(child));
                }
            } else {
                // Known non-regular special entries (FIFO, socket, device) need no stat().
                auto child = std::make_unique<Node>();
                child->path = child_path;
                child->type = EntryType::Other;
                child->is_completed = true;
                node.children.push_back(std::move(child));
            }
        }
    } // DirHandle closes the directory fd here before recursing into subdirs.

    for (const auto& subdir : subdirs) {
        Node child_node = scan_directory_posix(subdir, errors);
        node.bytes += child_node.bytes;
        if (!child_node.is_completed) {
            all_ok = false;
        }
        node.children.push_back(std::make_unique<Node>(std::move(child_node)));
    }

    node.is_completed = all_ok;
    return node;
}

Node scan_root_posix(const fs::path& path, std::vector<ScanError>& errors) {
    Node node;
    node.path = path;

    // Single lstat() on the root path retrieves both entry type and file size.
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) {
        const int err = errno;
        report_error(node, errors, path, make_errno_ec(err), "lstat");
        return node;
    }

    if (S_ISLNK(st.st_mode)) {
        node.type = EntryType::Symlink;
        node.is_completed = true;
    } else if (S_ISREG(st.st_mode)) {
        node.type = EntryType::File;
        node.bytes = safe_stat_size(st);
        node.is_completed = true;
    } else if (S_ISDIR(st.st_mode)) {
        return scan_directory_posix(path, errors);
    } else {
        node.type = EntryType::Other;
        node.is_completed = true;
    }

    return node;
}

#else

// ============================================================================
// Portable std::filesystem fallback (Windows and other non-POSIX platforms)
// ============================================================================

Node scan_entry(const fs::path& path, std::vector<ScanError>& errors) {
    std::error_code ec;
    Node node;
    node.path = path;

    const fs::file_status st = fs::symlink_status(path, ec);
    if (ec) {
        report_error(node, errors, path, ec, "symlink_status");
        return node;
    }

    if (fs::is_symlink(st)) {
        // Symlinks are skipped by policy (avoid cycles and double counting).
        node.type = EntryType::Symlink;
        node.is_completed = true;
    } else if (fs::is_regular_file(st)) {
        node.type = EntryType::File;
        const auto file_size = fs::file_size(path, ec);
        if (ec) {
            report_error(node, errors, path, ec, "file_size");
            return node;
        }
        node.bytes = file_size;
        node.is_completed = true;
    } else if (fs::is_directory(st)) {
        node.type = EntryType::Directory;
        fs::directory_iterator it(path, ec);
        if (ec) {
            report_error(node, errors, path, ec, "open_directory");
            return node;
        }

        bool all_ok = true;
        const fs::directory_iterator end;
        while (it != end) {
            Node child_node = scan_entry(it->path(), errors);
            node.bytes += child_node.bytes;
            if (!child_node.is_completed) {
                all_ok = false;
            }
            node.children.push_back(std::make_unique<Node>(std::move(child_node)));

            it.increment(ec);
            if (ec) {
                report_error(node, errors, path, ec, "read_directory");
                all_ok = false;
                break;
            }
        }

        node.is_completed = all_ok;
    } else {
        node.type = EntryType::Other;
        node.is_completed = true;
    }

    return node;
}

#endif

} // namespace

ScanResult scan_path(const fs::path& path) {
    std::vector<ScanError> errors;
#if !defined(_WIN32) && !defined(DISK_TREE_USE_STD_FS)
    Node node = scan_root_posix(path, errors);
#else
    Node node = scan_entry(path, errors);
#endif
    return {std::move(node), std::move(errors)};
}

void sort_tree(Node& node) {
    std::sort(node.children.begin(), node.children.end(), [](const auto& a, const auto& b) {
        if (a->bytes != b->bytes) {
            return a->bytes > b->bytes;
        }
        return a->path.filename() < b->path.filename();
    });

    for (auto& child : node.children) {
        if (child->type == EntryType::Directory) {
            sort_tree(*child);
        }
    }
}

} // namespace disk_tree
