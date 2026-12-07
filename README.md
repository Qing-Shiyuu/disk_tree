# disk_tree

A high-performance, cross-platform C++17 disk usage tree scanner.

## Current Status (v2)

- **Flat Arena Memory Layout (`DiskTree`)**: Packs all nodes into a contiguous `std::vector<Node>` (48 bytes/node on macOS libc++, short filenames via SSO) and all child links into a shared `std::vector<NodeId>` indexed by 4-byte `NodeId`s — eliminating per-node heap allocations, pointer chasing, and redundant full-path strings.
- **Fast POSIX Scanning Engine (macOS / Linux)**: Uses `opendir` / `readdir` (`d_type`) and `fstatat` relative to the open directory descriptor to minimize syscalls, keeping at most one open directory file descriptor via RAII (`DirHandle`).
- **Non-Recursive Linear Sort & Stats**: Sorts each directory's disjoint slice in `children` in a single flat pass (7.3x faster than `v1`), with on-demand `DiskTree::full_path(NodeId)` reconstruction.
- **Portable Fallback**: Retains a `std::filesystem` implementation for Windows (`#else` / `-DDISK_TREE_USE_STD_FS`).
- **Safe & Resilient**: Skips symlinks by policy (avoids cycles and double counting), handles permission errors without aborting, and propagates `[partial]` completion status upward with structured `ScanError` records.
- **Rich CLI**: Box-drawing tree output, human-readable sizes, parent-relative percentages, `--max-depth` / `--top` truncation with folded summaries, per-phase timing (`scan` vs `sort`), and throughput reporting.
- **Decoupled Core Library**: `disk_tree_core` has zero terminal/UI dependencies, ready for future multi-threading (`v3`), unit tests, Qt GUI, and MCP server targets.

## Performance Snapshot (v0 vs v1 vs v2)

Three-way interleaved benchmark on `/opt/homebrew/Cellar` (`90,915 entries`, `2.0 GB`, macOS Release `-O3`, warm VFS cache):

| Version | Scan Time | Sort Time | User / Sys CPU | Total Wall Time | Throughput | Peak Footprint |
|---|---|---|---|---|---|---|
| `v0` (`std::filesystem`) | `767.49 ms` | `28.71 ms` | `0.08 s / 0.71 s` | `0.80 s` | `114k entries/s` | `17.65 MB` |
| `v1` (POSIX + pointer tree) | `497.78 ms` | `28.32 ms` | `0.06 s / 0.45 s` | `0.53 s` | `173k entries/s` | `17.38 MB` |
| `v2` (POSIX + flat arena) | **`478.05 ms`** | **`3.88 ms`** | **`0.02 s / 0.45 s`** | **`0.48 s`** | **`189k entries/s`** | **`11.55 MB`** |

## Build

Debug build:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

Optimized Release build:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

Optional A/B build forcing the portable `std::filesystem` engine on POSIX:

```bash
cmake -S . -B build-v0 -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-DDISK_TREE_USE_STD_FS"
cmake --build build-v0
```

## Usage

```bash
./build-release/disk-tree [path] [options]
```

Options:
- `-d, --max-depth <N>`: Maximum directory depth to display (`0` = root only)
- `-n, --top <N>`: Show at most top `N` largest entries per directory
- `-h, --help`: Show help message

Exit codes:
- `0`: Completed without errors
- `1`: Invalid CLI arguments
- `2`: Scan completed with partial/access errors

Example:

```bash
./build-release/disk-tree ~/Downloads -d 2 -n 10
```

## Version History & Design Notes

- [v0 — Portable C++17 Baseline & CLI Architecture](docs/v0.md)
- [v1 — POSIX Fast-Path Scanner & ABAB Benchmark](docs/v1.md)
- [v2 — Flat Arena Node Pool, Short Filenames & Non-Recursive Sort](docs/v2.md)
