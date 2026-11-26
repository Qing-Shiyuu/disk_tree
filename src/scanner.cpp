#include "disk_tree/scanner.hpp"

#include <algorithm>
#include <memory>
#include <system_error>
#include <utility>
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
        // Skipping symlinks by policy (avoid cycles / double counting)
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

} // namespace

ScanResult scan_path(const fs::path& path) {
    std::vector<ScanError> errors;
    Node node = scan_entry(path, errors);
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
