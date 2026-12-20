# Query Serving Under Load

A C++20 serving demo that runs real scan and join queries through
[relational-query-engine](https://github.com/ryoikedaa/relational-query-engine),
then measures how a short FIFO queue and a deep FIFO queue behave when the same
open-loop load bursts above worker capacity.

The engine is pinned to public commit
`4d5731382c2e9ff44897117d5e520424f7673e16`.

```
arrival schedule → FIFO queue → workers → metrics
     open-loop         bounded      scan/join     p99, rejects,
     offers            admission    queries       on-time share
```

## Dependencies

- C++20 compiler (Apple Clang 14+ or GCC 12+ / Clang 14+)
- CMake ≥ 3.20
- SQLite 3 (`libsqlite3-dev` on Debian/Ubuntu; Homebrew `sqlite` on macOS)
- Network on the first configure, unless `RQE_SOURCE_DIR` points at a local
  engine checkout of the pinned commit

## Clean build and demo

```bash
rm -rf build
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/qsul demo
```

Optional local engine override:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DRQE_SOURCE_DIR=/absolute/path/to/relational-query-engine
```

Smoke benchmark, also used by CI:

```bash
./build/qsul_overload --smoke
```

## Measured comparison

These are committed local measurements on synthetic load from
[`results/overload_summary.txt`](results/overload_summary.txt). Raw per-request
samples are in [`results/overload_raw.csv`](results/overload_raw.csv). Both
policies used 2 workers, the same seed `20261221` schedule, and five trials.
Medians across those trials:

| Policy | Short-query p99 | Rejection rate | On-time completions/s |
| --- | ---: | ---: | ---: |
| short queue 4 | 25.153 ms | 0.306 | 223.780 |
| deep queue 64 | 165.864 ms | 0.160 | 147.344 |

The short queue measured short-query p99 25.153 ms, rejection rate 0.306,
on-time completions 223.780/s, and 0.688 of offered requests on time. The deep
queue measured short-query p99 165.864 ms, rejection rate 0.160, on-time
completions 147.344/s, and 0.453 of offered requests on time. Short queries had
a 25 ms budget and joins had an 80 ms budget. The deep queue rejects fewer
requests, but accepted short queries wait much longer, so fewer offered
requests finish within their respective latency budgets.

Reproduce the measured run:

```bash
./build/qsul_overload --measure --summary results/overload_summary.txt --raw results/overload_raw.csv
```

Latency budgets were fixed before the comparison: 25 ms for scan queries and
80 ms for join queries. End-to-end time starts at the scheduled arrival.
Rejections and failures count against the offered denominator. See the summary
file for driver delay, queue wait, and every trial.

## What the code does

- `qsul demo` prepares fixed-seed tables and runs one scan and one join.
- `BoundedExecutor` admits work into a finite FIFO queue and runs it on a fixed
  worker pool.
- Known-answer checks compare row contents and duplicate counts against
  expected fixtures and, for joins, the engine SQLite oracle.

## License

No license file is included until one is explicitly approved for this repository.
