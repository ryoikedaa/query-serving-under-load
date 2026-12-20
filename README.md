# Query Serving Under Load

C++20 / CMake demo that serves real in-memory queries through
[relational-query-engine](https://github.com/ryoikedaa/relational-query-engine).

This project integrates the engine, prepares fixed-seed synthetic tables, and
exposes two query classes through a local CLI and a small in-process request API.
A bounded executor runs those queries on a fixed worker pool. Later load-serving
work is out of scope for the current code.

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
./build/qsul_executor_tests
```

ThreadSanitizer, where the toolchain supports it:

```bash
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DQSUL_ENABLE_TSAN=ON
cmake --build build-tsan -j
./build-tsan/qsul_executor_tests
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

## Bounded executor

`qsul::BoundedExecutor` owns a fixed number of worker threads and a
mutex-protected FIFO queue. A condition variable waits on the predicate
`closed || !queue.empty()`. Queue capacity counts pending requests only; work
already running does not occupy a slot. `try_submit` is nonblocking and returns
`Accepted`, `QueueFull`, or `Shutdown`.

Full-queue checks, admission, and the transition to closing all happen while
holding the queue mutex. Query work runs after the worker releases that lock.

### Ownership

| Step | Request inputs | Result state |
| --- | --- | --- |
| Before submit | Caller | None |
| `QueueFull` or `Shutdown` | Caller still owns the inputs; no outcome is created | None |
| `Accepted` | Executor owns the moved task in the pending queue | Shared future / completion counter owned by the request state |
| After dequeue | Worker owns the task; the pending slot is free | Worker owns mutable query state and the result table |
| During execution | Shared catalog/server tables stay with the caller and must remain alive and immutable until `shutdown()` returns | Worker writes the result locally |
| Terminal publish | Worker releases the task | Caller owns `TerminalOutcome` after `future.get()` |

### Shutdown

The first `shutdown()` call rejects new submissions, wakes every worker, drains
accepted tasks, and joins the threads. Later `shutdown()` calls are no-ops. The
destructor calls `shutdown()`.

Every accepted request reaches exactly one terminal outcome, including query
failures. A thrown task becomes `TerminalStatus::Failed`; the worker continues
and can serve later requests. Rejected submissions never produce an outcome.

Executor tests cover single-worker FIFO order, a full queue, concurrent
producers, task failure, idle shutdown, and shutdown while work is queued. Each
accepted query result is compared with the known fixture.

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
| `include/qsul/` | Catalog, in-process server, bounded executor, known-answer fixtures |
| `src/` | Catalog prep, request execution, executor, CLI |
| `tests/known_answer.cpp` | Known-answer and serving checks |
| `tests/executor.cpp` | Deterministic executor and shutdown checks |
| `cmake/LoadRelationalQueryEngine.cmake` | Pin, fetch, and local override |

## License

No license file is included until one is explicitly approved for this repository.
