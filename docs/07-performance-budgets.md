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

### Run SQL file

The fixture is generated at run time: 200,000 `INSERT`s of about 256 bytes, 47 MB.
`tst_scriptcheckspeed` needs no database; `tst_scriptbudgets` runs against
`BAZASHI_TEST_PG_DSN` and uses `psql -1 -f` as the reference when psql is installed.

| Budget | Threshold | How it is measured |
|---|---|---|
| Check pass over the fixture | ≤ 300 ms (Release) | `tst_scriptcheckspeed` |
| First statement sent, after the check | ≤ 100 ms | `start()` to the first progress report with `sent > 0`, connecting included |
| GUI event-loop gap during the run | ≤ 50 ms | 5 ms heartbeat on the GUI thread |
| Peak RSS delta during the run | ≤ 60 MB | `VmRSS`, sampled with the heartbeat |
| Throughput on localhost | within 10% of `psql -1 -f` | same fixture, same table |
| Throughput with 2 ms round trips | ≥ 5× `psql -1 -f` | 3,000 statements through an in-test TCP proxy adding 1 ms each way |
| Cancel → rolled back | ≤ 500 ms | cancel during `pg_sleep(30)` to the run's end |

Recorded so far, 2026-12-16, without a database: the check pass takes **71 ms** (89 ms
counting statement kinds) in a Release build and 343 ms in Debug. The budgets that need a
server have **not been measured yet**; they are not claimed as met until they have.

### CSV import

An import streams the file through one `COPY … FROM STDIN` inside its transaction. The
reference is the importer it replaced: multi-row `INSERT`s of 500 rows, one round trip
and one parse-and-plan each, rebuilt inside the test from `planImport`. The fixture is
100,000 rows of four typed columns, generated at run time.

| Budget | Threshold | How it is measured |
|---|---|---|
| Import time | ≥ 5× faster than the `INSERT` batches | `tst_importbudgets`, same file, same table |
| GUI event-loop gap during the import | ≤ 50 ms | 1 ms heartbeat on the GUI thread |

**Not measured yet**: both need a server. The test fails only if COPY is slower than
the batches it replaced, or if the interface stalls for two seconds.

### Scrolling a result with long values

`tst_resultscroll` needs no database. It builds one 500-row page (a console page) of
five columns, one of which is a pretty-printed JSON document of about 20 KB with a
newline between every element. It then scrolls a themed 1600×900 `ResultGrid` from top to
bottom, three rows per step (one wheel notch), and repaints each step synchronously.

| Budget | Threshold | How it is measured |
|---|---|---|
| Scroll step, 20 KB values | ≤ 16 ms target; fails at 1 s | `setValue` plus `viewport()->repaint()`, averaged over 155 steps |
| Fitting the columns to the first page | — | `fitColumnsOnce()`, recorded |

Recorded 2026-12-18, offscreen in the Ubuntu 26.04 build container (Qt 6.10.2, the
bundled mono font). Short values were 4.5 ms a step both before and after the fix.

| | Debug (`ci`) | RelWithDebInfo (`release`) |
|---|---|---|
| Scroll step, before | **190 ms** | **182 ms** |
| Scroll step, after | **7.1 ms** | **7.2 ms** |
| Column fit, before | 2 156 ms | 2 103 ms |
| Column fit, after | 41 ms | 40 ms |

The time was never in our code. `ResultTableModel::data()` cost 0.3 ms a step in Debug
and 0.1 ms in RelWithDebInfo, every role included. That is also why the two builds
measured the same: the rest was Qt laying out and eliding each cell's *whole* display
text on every paint, in the distribution's optimised Qt either way. The cost grew with
the length of the string. Cut to 300, 1,000, 4,000 and 20,000 characters, the step took
13, 27, 84 and 406 ms in RelWithDebInfo. The application stylesheet roughly doubles it
because it lays the text out more than once per cell: 191 ms themed against 91 ms
under plain Fusion.

So `ResultCellDelegate` hands the style no more characters than the cell can show:
three per average character width of the column, with line breaks drawn as ↵ and a
trailing … when anything was cut. The cut is made at the paint. DisplayRole and EditRole
still carry the whole value, so Copy, export, editing and "filter to this value" read
what the server sent. `tst_resultgrid` checks this, and it fails when the delegate is
removed.

Not measured: painting through xcb or Wayland. The container has no display server, so
these numbers do not cover a compositor or the X server's own share of a repaint.

## Enforced result storage limits

Ordinary executions stop at **1,000,000 rows or 128 MiB** of owned chunk storage.
Sessions hosted by the application's `DbIoPool` share **256 MiB** across retained
results and chunks awaiting delivery. The accounting includes chunk objects, cell
arrays (including NULL cells) and raw payload. Reservations happen before copying
and are released only when the final chunk reference is gone.

These are storage limits, **not an RSS ceiling**. libpq's current `PGresult`, its
network buffers, metadata, allocator overhead and other application state are not
included. An unusually wide server value can therefore consume substantial memory
before bazashi refuses to copy it. Server-side fetching and backpressure remain
separate work.

A limit reports an incomplete result, preserves rows already shown and cancels and
drains the execution. Whole-table export removes the cumulative row/byte limit,
releasing chunks as it writes; the shared live-memory limit remains active. It can
fail if queued chunks exhaust that budget and never commits an incomplete output.

`tst_resultmemory` checks shared reservations, concurrent producers and release by
the last consumer. `tst_resultlimits` exercises row/byte limits, wide rows, NULL
storage, multiple sessions, streaming and transaction state against PostgreSQL.

## Hardening checkpoint — 2026-09-10

Debug CI preset, Qt 6.11.2, libpq/PostgreSQL 18.6, isolated local server and offscreen
platform. These measurements include the headless rehearsal (no session bus or font
configuration), so they are not a direct comparison with the earlier desktop run.

| Measurement | Recorded |
|---|---|
| One open connection, idle | 59 MB process RSS; +2 MB over an empty window |
| Ten console open/close rounds | 61 MB, from 59 MB |
| Empty-window construction | 36 ms; +1 MB |
| 200,000 rows, 100 chunks | 1,924 ms |
| First rows painted | 86 ms |
| Worst event-loop gap | 81 ms |
| RSS delta for the large result | 85 MB; peak process RSS 140 MB |

Local evidence is in `build/review/` (ignored build artifacts). The native Hyprland
check used a tiled window at 125% scale; it was a visual/interaction check, not the
source of these performance measurements. Full release acceptance is tracked in
the [roadmap](04-roadmap.md).

## Measured on 2026-08-27

Reference numbers from `ctest -L perf` on a 16-thread developer machine against the
Docker PostgreSQL 18 fixture, 200 000 rows x 10 columns (~100 MB of payload):

### Idle, which is where a client spends its life

Measured with `tests/perf/tst_idlefootprint.cpp` and by sampling `/proc/<pid>/status`
of the real binary, offscreen, under an isolated `XDG_*`.

| | Budget | Measured |
|---|---|---|
| Empty window, resident | < 150 MB added | **+2 MB** over the process baseline |
| Empty window, time to build | < 3 s | **17 ms** |
| One open connection, idle | < 120 MB added | **+5 MB** |
| Ten consoles opened and closed | < 40 MB left behind | **+1 MB** |
| Whole process, idle, no connection | — | **68 MB** resident, 2 threads |
| Release binary | — | **2.0 MB**, 1.6 MB stripped |

The 68 MB is almost entirely Qt Widgets, Qt Gui and the platform plugin: it is
the floor for a Qt Widgets application on this machine, not something the code
is spending. What the application itself adds to have a database open is the
+5 MB, which is two libpq connections, a schema tree and the completion
catalog. For comparison, a JVM-based client typically sits between 700 MB and
1.5 GB in the same state — that difference is the whole reason for the
technology choice in ADR-0001, and it is worth continuing to measure rather
than assuming.

The ten-consoles number is a leak check rather than a budget. Allocator
behaviour makes an exact return impossible to assert, so what is checked is the
shape: opening and closing ten tabs must not cost ten tabs' worth for ever.

### Typing, which happens more than anything else

Measured with `tests/perf/tst_completionspeed.cpp`, `tst_catalogspeed.cpp` and a
throwaway benchmark of the matcher. A keystroke has about 16 ms before it is
late, and the editor has to repaint inside that too.

| | Budget | Measured |
|---|---|---|
| Deciding what to suggest, 333-character statement | < 200 µs | **15 µs** |
| Reading aliases from the statement | < 200 µs | **21 µs** |
| Building the suggestion list, 400 relations x 25 columns | < 2 ms | **127 µs** |
| Filtering the sidebar, 400 names, worst query | — | **164 µs** (was 2 385 µs) |

The sidebar number is the one that moved. It was calling `fuzzyMatch`, whose
dynamic program works out *how well* a name matched, and then discarding the
score to decide only whether to hide a row. `fuzzyMatches` answers the yes/no
question with a single forward walk: 15x faster on the worst query and 32x on
the common one. A test asserts the two can never disagree — if they did, a row
would be hidden that the palette would show, and nothing on screen would
explain it.

Everything else measured comfortably inside budget and was left alone.

### Streaming a large result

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
