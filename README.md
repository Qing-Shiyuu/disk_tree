# disk_tree

A cross-platform C++17 disk usage tree scanner.

## Features

- Recursive directory scanning with non-throwing `std::error_code` handling
- Safe symlink skipping (avoids cycles and double counting)
- Per-level sorting by size (descending) with filename tie-breaker
- Tree rendering with `--max-depth`, `--top`, human-readable sizes, percentages, and scan duration
- Decoupled core library (`disk_tree_core`) ready for future CLI, Qt GUI, and MCP adapters

## Build

```bash
cmake -S . -B build
cmake --build build
```

For an optimized Release build:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

## Usage

```bash
./build/disk-tree [path] [options]
```

Options:
- `-d, --max-depth <N>`: Maximum directory depth to display (`0` = root only)
- `-n, --top <N>`: Show at most top `N` largest entries per directory
- `-h, --help`: Show help message

Example:

```bash
./build/disk-tree ~/Downloads -d 2 -n 10
```
