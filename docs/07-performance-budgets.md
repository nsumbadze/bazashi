# Performance budgets

These are **regression budgets with recorded measurements**, not pass/fail gates. Shared
CI runners can miss a tight paint deadline with no product regression whatsoever, so every
run records the actual number and only egregious breaches fail the build. A budget that
fails randomly gets disabled by the third person who sees it, and then it protects nothing.

| Budget | Threshold | How it is measured |
|---|---|---|
| First rows painted after the server's first chunk | ≤ 300 ms | recorded |
| Cancel request → `57014` observed | hard assert ≤ 10 s, **actual recorded every run**; local target ≤ 1 s | integration test against `pg_sleep(30)` |
| GUI event-loop heartbeat gap while ingesting 200k rows | max gap ≤ 100 ms, 16 ms timer | recorded |
| Peak RSS delta, 200k-row fixture (10 columns, ~100 MB payload) | ≤ 400 MB | recorded |
| Chunk size | 2000 rows, configurable | — |
| Heap allocations per chunk | ≤ 3 amortized | counting allocator, **`ResultChunkBuilder` steady state only** |
| Payload copies across the thread boundary | 0 | pointer identity between emitted and received chunk |
| `QWidget`s per cell | 0 | widget count stays bounded while row count is large |

## Measured on 2026-08-27

Reference numbers from `ctest -L perf` on a 16-thread developer machine against the
Docker PostgreSQL 18 fixture, 200 000 rows x 10 columns (~100 MB of payload):

| | Budget | Measured |
|---|---|---|
| First rows painted | ≤ 300 ms | **34 ms** |
| Worst event-loop gap while ingesting | ≤ 100 ms | **23 ms** |
| RSS delta | ≤ 400 MB | **85 MB** (peak 147 MB) |
| Allocations per chunk | ≤ 3 | **3** |
| Payload copies across the thread boundary | 0 | **0** |
| Widgets created per cell | 0 | **0** |
| Whole result | — | 1 027 ms, 100 chunks |

An 85 MB delta for a 100 MB payload is the design working: the rows exist once, in the
chunk arenas, and the model holds pointers to them.

These are a reference point, not a target to defend on every machine. CI numbers will be
worse and that is expected.

## A budget that measured nothing

The first version of the memory budget reported "0 MB" on every run and passed. It read
`/proc/self/status` with a `while (!file.atEnd())` loop -- and procfs reports a file size
of zero, which `QFile::atEnd()` believes, so the loop body never ran.

A green check that measures nothing is worse than no check, because it also stops anyone
from looking. The reader now loops until `readLine()` comes back empty, and the test
fails outright if it cannot read `VmRSS` at all.

## Definitions that matter

**"Allocations per chunk"** means allocations performed by `ResultChunkBuilder` in steady
state. It explicitly excludes first-result column metadata and any allocation performed by
Qt or libpq. Without that scoping the number would measure the whole world and mean
nothing.

**"Zero payload copies"** is asserted structurally, by comparing the address of the chunk
the session emitted with the address of the chunk the model received. If they match, the
data crossed the thread boundary once, as a pointer.

**"Zero widgets per cell"** is what makes a large result set viable at all. `QTableView`
over `QAbstractTableModel` materializes only visible cells; `setIndexWidget` would defeat
that, so it is not used and a test guards against it.

## Why cancellation gets a tolerant assertion

The interesting property is *that the query dies server-side*, not that it dies within
some particular millisecond. A one-second assertion looks rigorous and is simply flaky on
a loaded runner. So the test asserts `57014` arrives within a generous deadline, and
records the real latency so a genuine regression from 40 ms to 4 s is visible in the trend
even though neither run failed.
