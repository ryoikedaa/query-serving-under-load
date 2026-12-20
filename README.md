# Query Serving Under Load

C++20 / CMake demo that serves real in-memory queries through
[relational-query-engine](https://github.com/ryoikedaa/relational-query-engine).

This milestone integrates the engine, prepares fixed-seed synthetic tables, and
exposes two query classes through a local CLI and a small in-process request API.
It does not include a bounded executor or later load-serving work.

## Source revision

| Item | Value |
| --- | --- |
| Engine repository | `https://github.com/ryoikedaa/relational-query-engine` |
| Pinned public commit | `4d5731382c2e9ff44897117d5e520424f7673e16` |
| Commit subject | Apply right-side filters in the SQLite oracle |
| Default fetch | CMake `FetchContent` at that commit |
| Local override | `-DRQE_SOURCE_DIR=/absolute/path/to/relational-query-engine` |

The pinned revision is the public `main` tip of the engine repository. The engine
is header-only C++20 and already defines the CMake interface target `rqe_headers`,
so this project adds that tree with `add_subdirectory` rather than wrapping a
new package layout.

Override the fetch with a local checkout of the same revision:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DRQE_SOURCE_DIR="$HOME/projects/relational-query-engine-split"
```

If the override is a Git checkout, CMake warns when `HEAD` is not the pinned
commit. A local `~/projects/relational-query-engine` working tree may have the
same files as the public commit while sitting on rewritten local history; prefer
a checkout whose `HEAD` is `4d5731382c2e9ff44897117d5e520424f7673e16`.

## Prerequisites

- C++20 compiler (Apple Clang 14+ or GCC 12+ / Clang 14+)
- CMake ≥ 3.20
- SQLite 3 (engine oracle / CMake `find_package(SQLite3)`)
- Network access on the first configure, unless `RQE_SOURCE_DIR` is set

macOS (Homebrew):

```bash
brew install cmake sqlite
```

On this project, Apple platforms also prepend `/opt/homebrew/opt/sqlite` to
`CMAKE_PREFIX_PATH` when that keg is present.

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build -R '^qsul_' --output-on-failure
./build/qsul check
./build/qsul demo
```

Clean rebuild:

```bash
rm -rf build
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/qsul_known_answer
./build/qsul check
```

## Serving interface

`qsul::QueryServer` is the in-process API:

1. `prepare_catalog()` builds immutable shared tables.
2. `QueryServer::execute(QueryRequest)` runs one request and returns rows plus
   execution time.

CLI:

| Command | Role |
| --- | --- |
| `qsul demo` | Prepare fixtures, then serve both query classes |
| `qsul request scan` | Serve the scan/filter/project class |
| `qsul request join` | Serve the join class |
| `qsul check` | Known-answer fixtures for both classes |

## Query classes

Both classes call operators from the pinned engine (`scan`, `filter`, `project`,
`equijoin` / `execute`). Inputs are synthetic and generated in-process.

| Class | Plan | Demo inputs |
| --- | --- | --- |
| `scan` | `scan` → `filter(payload < 400)` → `project(id, payload)` | 25,000 rows, seed `20261220` |
| `join` | `scan` → `filter(left.payload >= 200)` → nested-loop equijoin(`id`) → project | 4,500 × 4,500 rows, seed `20260314`, key domain 400 |

Fixture generation is outside request timing. Shared catalog tables are held as
`shared_ptr<const Table>`. Each request copies through engine operators and keeps
mutable query state local to the call. The nested-loop algorithm is the demo
default for the join class so the two classes separate on a laptop; hash join is
still covered by the known-answer checks. On this machine a Release demo run is
about 1 ms for `scan` and about 15 ms for `join`, with fixture prep under 1 ms
and excluded from those request times.

## Known-answer fixtures

`qsul check` and `qsul_known_answer` compare complete row contents and duplicate
counts (typed multisets, not counts alone).

- Scan fixture: filter `payload < 30`, project `payload`. Expected rows
  `{10, 20, 20, 5, 20}` — payload `20` appears three times.
- Join fixture: repeated key `7`, two identical left rows `(7, 100)`, right rows
  `(7, 300)` and `(7, 301)`. After `payload >= 100`, the result has six rows;
  `(7, 100, 7, 300)` and `(7, 100, 7, 301)` each appear twice.

The engine SQLite oracle (`rqe::sqlite_execute_reference`) checks the join
fixture. That oracle is join-plan only, so the scan fixture is checked with a
direct SQLite `SELECT payload FROM scan_t WHERE payload < 30` reference.

## Layout

| Path | Role |
| --- | --- |
| `include/qsul/` | Catalog, in-process server, known-answer fixtures |
| `src/` | Catalog prep, request execution, CLI |
| `tests/known_answer.cpp` | Known-answer and serving checks |
| `cmake/LoadRelationalQueryEngine.cmake` | Pin, fetch, and local override |

## License

No license file is included until one is explicitly approved for this repository.
