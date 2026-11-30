# disk_tree

A high-performance, cross-platform C++17 disk usage tree scanner.

## Current Status (v1)

- **Fast POSIX Scanning Engine (macOS / Linux)**: Uses `opendir` / `readdir` (`d_type`) and `fstatat` relative to the open directory descriptor to eliminate redundant `stat` syscalls and repeated path walks, while keeping at most one open directory file descriptor via RAII (`DirHandle`).
- **Portable Fallback**: Retains a `std::filesystem` implementation for Windows (`#else` / `-DDISK_TREE_USE_STD_FS`).
- **Safe & Resilient**: Skips symlinks by policy (avoids cycles and double counting), handles permission errors without aborting, and propagates `[partial]` completion status upward with structured `ScanError` records.
- **Rich CLI**: Box-drawing tree output, human-readable sizes, parent-relative percentages, `--max-depth` / `--top` truncation with folded summaries, per-phase timing (`scan` vs `sort`), and throughput reporting.
- **Decoupled Core Library**: `disk_tree_core` has zero terminal/UI dependencies, ready for future Qt GUI, MCP server, and unit test targets.

## Performance Snapshot (v1 vs v0)

Interleaved ABAB benchmark on `/opt/homebrew/Cellar` (`90,915 entries`, `2.0 GB`, macOS Release `-O3`, warm VFS cache):

| Version | Scan Time | Total Wall Time | Throughput | Instructions Retired | Peak RSS |
|---|---|---|---|---|---|
| `v0` (`std::filesystem`) | `703.10 ms` | `0.73 s` (`0.64 s` sys) | `124k entries/s` | `7.80B` | `16.9 MB` |
| `v1` (POSIX fast path) | **`443.25 ms`** | **`0.48 s`** (`0.40 s` sys) | **`192k entries/s`** | **`4.54B` (-42%)** | `16.5 MB` |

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
