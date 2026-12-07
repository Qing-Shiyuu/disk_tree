#include "disk_tree/node.hpp"
#include "disk_tree/scanner.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct CliOptions {
    fs::path target_path = ".";
    std::optional<std::size_t> max_depth;
    std::optional<std::size_t> top_n;
    bool show_help = false;
};

void print_usage(std::ostream& os, std::string_view program_name) {
    os << "Usage: " << program_name << " [path] [options]\n\n"
       << "Options:\n"
       << "  -d, --max-depth <N>   Maximum directory depth to display (0 = root only)\n"
       << "  -n, --top <N>         Show at most top N largest entries per directory\n"
       << "  -h, --help            Show this help message\n\n"
       << "Examples:\n"
       << "  " << program_name << " .\n"
       << "  " << program_name << " ~/Downloads -d 2 -n 10\n";
}

std::optional<std::size_t> parse_non_negative_size(std::string_view sv) {
    if (sv.empty()) {
        return std::nullopt;
    }
    std::size_t value = 0;
    const char* begin = sv.data();
    const char* end = sv.data() + sv.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value);
    if (ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return value;
}

bool parse_args(int argc, char* argv[], CliOptions& opts, std::string& error_msg) {
    bool has_path = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];

        if (arg == "-h" || arg == "--help") {
            opts.show_help = true;
            return true;
        }

        if (arg == "-d" || arg == "--max-depth") {
            if (i + 1 >= argc) {
                error_msg = "Missing value for " + std::string(arg);
                return false;
            }
            const auto parsed = parse_non_negative_size(argv[++i]);
            if (!parsed) {
                error_msg = "Invalid non-negative integer for " + std::string(arg) + ": " + argv[i];
                return false;
            }
            opts.max_depth = *parsed;
        } else if (arg == "-n" || arg == "--top") {
            if (i + 1 >= argc) {
                error_msg = "Missing value for " + std::string(arg);
                return false;
            }
            const auto parsed = parse_non_negative_size(argv[++i]);
            if (!parsed) {
                error_msg = "Invalid non-negative integer for " + std::string(arg) + ": " + argv[i];
                return false;
            }
            opts.top_n = *parsed;
        } else if (!arg.empty() && arg.front() == '-') {
            error_msg = "Unknown option: " + std::string(arg);
            return false;
        } else {
            if (has_path) {
                error_msg = "Unexpected extra path argument: " + std::string(arg);
                return false;
            }
            opts.target_path = fs::path(arg);
            has_path = true;
        }
    }

    return true;
}

std::string entry_type_to_string(disk_tree::EntryType type) {
    switch (type) {
        case disk_tree::EntryType::File:      return "[F]";
        case disk_tree::EntryType::Directory: return "[D]";
        case disk_tree::EntryType::Symlink:   return "[S]";
        case disk_tree::EntryType::Other:     return "[O]";
        default:                              return "[?]";
    }
}

std::string format_size(std::uintmax_t bytes) {
    constexpr std::uintmax_t KB = 1024;
    constexpr std::uintmax_t MB = 1024 * KB;
    constexpr std::uintmax_t GB = 1024 * MB;

    std::ostringstream oss;
    if (bytes >= GB) {
        oss << std::fixed << std::setprecision(1)
            << (static_cast<double>(bytes) / static_cast<double>(GB)) << " GB";
        return oss.str();
    } else if (bytes >= MB) {
        oss << std::fixed << std::setprecision(1)
            << (static_cast<double>(bytes) / static_cast<double>(MB)) << " MB";
        return oss.str();
    } else if (bytes >= KB) {
        oss << std::fixed << std::setprecision(1)
            << (static_cast<double>(bytes) / static_cast<double>(KB)) << " KB";
        return oss.str();
    } else {
        return std::to_string(bytes) + " bytes";
    }
}

std::string format_percent(std::uintmax_t part, std::uintmax_t total) {
    const double pct = (total > 0)
        ? (100.0 * static_cast<double>(part) / static_cast<double>(total))
        : 0.0;
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1) << pct << "%";
    return oss.str();
}

std::string format_duration_ms(double elapsed_ms) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2);
    if (elapsed_ms >= 1000.0) {
        oss << (elapsed_ms / 1000.0) << " s";
    } else {
        oss << elapsed_ms << " ms";
    }
    return oss.str();
}

void print_children(
    const disk_tree::DiskTree& tree,
    disk_tree::NodeId parent_id,
    const std::string& child_prefix,
    std::size_t child_depth,
    const CliOptions& opts
);

void print_node(
    const disk_tree::DiskTree& tree,
    disk_tree::NodeId node_id,
    const std::string& prefix,
    bool is_last,
    std::uintmax_t parent_bytes,
    std::size_t depth,
    const CliOptions& opts
) {
    // Tree is read-only during printing, so taking a const reference is safe.
    const auto& node = tree.nodes[node_id];

    std::cout << prefix
              << (is_last ? "└── " : "├── ")
              << entry_type_to_string(node.type) << " "
              << node.name << " - "
              << format_size(node.bytes)
              << " (" << format_percent(node.bytes, parent_bytes) << ")"
              << (node.is_completed ? "" : " [partial]")
              << "\n";

    const std::string next_prefix = prefix + (is_last ? "    " : "│   ");
    print_children(tree, node_id, next_prefix, depth + 1, opts);
}

void print_children(
    const disk_tree::DiskTree& tree,
    disk_tree::NodeId parent_id,
    const std::string& child_prefix,
    std::size_t child_depth,
    const CliOptions& opts
) {
    const auto& parent = tree.nodes[parent_id];
    if (parent.children_count == 0) {
        return;
    }
    if (opts.max_depth && child_depth > *opts.max_depth) {
        return;
    }

    const std::size_t total_count = parent.children_count;
    const std::size_t shown_count = opts.top_n
        ? std::min(total_count, *opts.top_n)
        : total_count;
    const bool has_hidden = shown_count < total_count;

    // Direct child IDs are stored contiguously in tree.children[children_offset .. +children_count).
    for (std::size_t i = 0; i < shown_count; ++i) {
        const disk_tree::NodeId child_id = tree.children[parent.children_offset + i];
        const bool is_last = !has_hidden && (i + 1 == shown_count);
        print_node(tree, child_id, child_prefix, is_last, parent.bytes, child_depth, opts);
    }

    if (has_hidden) {
        const std::size_t hidden_count = total_count - shown_count;
        std::uintmax_t hidden_bytes = 0;
        for (std::size_t i = shown_count; i < total_count; ++i) {
            const disk_tree::NodeId child_id = tree.children[parent.children_offset + i];
            hidden_bytes += tree.nodes[child_id].bytes;
        }

        std::cout << child_prefix
                  << "└── ... and " << hidden_count
                  << (hidden_count == 1 ? " more item" : " more items")
                  << " (" << format_size(hidden_bytes)
                  << ", " << format_percent(hidden_bytes, parent.bytes) << ")\n";
    }
}

void print_tree(const disk_tree::DiskTree& tree, const CliOptions& opts) {
    if (tree.empty()) {
        return;
    }

    // Node 0 is always the root; its full display path lives in tree.root_path.
    const auto& root = tree.nodes[0];
    std::cout << entry_type_to_string(root.type) << " "
              << tree.root_path.string() << " - "
              << format_size(root.bytes)
              << (root.is_completed ? "" : " [partial]")
              << "\n";

    print_children(tree, 0, "", 1, opts);
}

struct TreeStats {
    std::size_t files = 0;
    std::size_t dirs = 0;
    std::size_t symlinks = 0;
    std::size_t others = 0;

    std::size_t total() const {
        return files + dirs + symlinks + others;
    }
};

// Flat linear scan over the arena; no recursion needed.
TreeStats collect_stats(const disk_tree::DiskTree& tree) {
    TreeStats stats;
    for (const auto& node : tree.nodes) {
        switch (node.type) {
            case disk_tree::EntryType::File:      stats.files++; break;
            case disk_tree::EntryType::Directory: stats.dirs++; break;
            case disk_tree::EntryType::Symlink:   stats.symlinks++; break;
            default:                              stats.others++; break;
        }
    }
    return stats;
}



} // namespace

int main(int argc, char* argv[]) {
    CliOptions opts;
    std::string error_msg;
    if (!parse_args(argc, argv, opts, error_msg)) {
        std::cerr << "Error: " << error_msg << "\n\n";
        print_usage(std::cerr, argv[0]);
        return 1;
    }

    if (opts.show_help) {
        print_usage(std::cout, argv[0]);
        return 0;
    }

    const auto t0 = std::chrono::steady_clock::now();
    auto result = disk_tree::scan_path(opts.target_path);
    const auto t1 = std::chrono::steady_clock::now();
    disk_tree::sort_tree(result.disk_tree);
    const auto t2 = std::chrono::steady_clock::now();

    print_tree(result.disk_tree, opts);

    const TreeStats stats = collect_stats(result.disk_tree);

    const double scan_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double sort_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    const double total_ms = scan_ms + sort_ms;
    const double entries_per_sec = (total_ms > 0.0)
        ? (static_cast<double>(stats.total()) / (total_ms / 1000.0))
        : 0.0;

    std::cout << "\nScanned " << stats.total() << " entries ("
              << stats.files << " files, "
              << stats.dirs << " dirs, "
              << stats.symlinks << " symlinks, "
              << stats.others << " others)\n"
              << "Time: scan " << format_duration_ms(scan_ms)
              << ", sort " << format_duration_ms(sort_ms)
              << ", total " << format_duration_ms(total_ms)
              << " (" << static_cast<std::uintmax_t>(entries_per_sec) << " entries/s)\n";

    if (!result.errors.empty()) {
        std::cerr << "\nErrors (" << result.errors.size() << "):\n";
        for (const auto& err : result.errors) {
            std::cerr << "  - [" << err.operation << "] "
                      << err.path.string() << " - "
                      << err.ec.message() << "\n";
        }
        return 2;
    }

    return 0;
}
