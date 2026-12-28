# Architecture

## Layers

```
core   pure logic. No Qt GUI, no libpq, no sqlite.
       Error, SourceLocation, QuerySourceSpan, sql::Splitter, sql::Classifier,
       Redactor, FuzzyMatcher, versioning helpers.

db     database access.
  api/   ConnectionConfig, Capabilities, FeatureTag + feature interfaces,
         ColumnMeta, ResultChunk, CommandSummary, QueryEvents, DatabaseAdapter.
  pg/    PgSession (reactor + state machine), PgAdapter, PgError, PgIntrospect,
         PgTypeMap, PgFeatures, PgBlockingWorker.

app    orchestration and local state.
       DbIoPool, Connection, SessionHandle, WorkspaceStore, SecretStore,
       HistoryStore, CommandRegistry, SafetyPolicy.

ui     Qt Widgets. Never includes libpq-fe.h.
       MainWindow, ConnectionDialog, SchemaTreeModel, EditorTabs, SqlHighlighter,
       ResultTableModel, ResultGrid, StatusStrip, CommandPalette, ThemeManager.
```

The boundary is enforced by what each CMake target links, not by discipline.
`bazashi_core` links only `Qt6::Core`; `bazashi_ui` does not link libpq.

## The life of one query

```
 GUI thread                      I/O thread (shared)            PostgreSQL
 ──────────                      ───────────────────            ──────────
 Ctrl+Return
   splitter picks statement
   QuerySourceSpan captured
   Connection::execute() ──────► queued call
                                 (queue if session busy)
                                 [read-only? re-assert GUC]───► SET default_…=on
                                 [read-only? open wrapper]────► BEGIN READ ONLY
                                 PQsendQueryParams ───────────► Parse/Bind/Execute/Sync
                                 PQflush until 0
                                 (write notifier while flushing)
                                 PQconsumeInput ◄────────────── rows
                                 PQgetResult
   ResultStarted(ColumnMeta) ◄─── first result: column metadata
   RowsChunk(shared_ptr) ◄─────── sealed immutable chunk (2000 rows)
     beginInsertRows/…             …bounded work per activation, then yield
   RowsChunk(shared_ptr) ◄───────
   ResultFinished(summary) ◄────── terminal status, tag, timings
                                 PQgetResult until nullptr  (drain)
                                 PQtransactionStatus() ─────────► reported as state
                                 [wrapper still open? COMMIT, or ROLLBACK after an error]
                                 [user's own txn? SET TRANSACTION READ ONLY]
 QTableView paints visible cells only
```

## Result ownership

The producer seals a chunk and never touches it again; exactly one pointer crosses the
thread boundary.

```cpp
struct Cell { std::uint64_t offset; std::uint32_t length; std::uint32_t flags; };

class ResultChunk {          // immutable once built
    std::vector<std::byte> m_bytes;   // arena of raw PostgreSQL bytes
    std::vector<Cell>      m_cells;   // row-major, columnCount per row
};
```

`ResultTableModel` (GUI thread) owns `std::vector<std::shared_ptr<const ResultChunk>>`
plus a prefix-sum row index; locating row *n* is an `upper_bound`. Cells are converted to
`QString` only when a visible cell asks for one. No per-cell widget is ever created.

Column metadata arrives as its own `ResultStarted` event rather than riding on the first
chunk — otherwise a zero-row result would have nowhere to carry its headers.

`DbIoPool` gives its sessions a shared `ResultMemoryBudget` (256 MiB). Before copying,
the producer reserves the chunk object, cell array and exact payload size. A move-only
reservation lives in the chunk and releases the charge when its last consumer lets go,
including chunks still in Qt's event queue. Ordinary executions also stop at 128 MiB
or one million delivered rows. Limits produce a `ResourceLimit` error, preserve partial
rows, cancel further work and drain the connection. Whole-table exports waive only the
cumulative limits, because they consume and release chunks. libpq buffers, metadata and
allocator overhead are outside this accounting; it is not an RSS limit.

Logical results are tracked by **terminal status and command tag**, never by counting
`PGresult` objects: in chunked mode a single statement legitimately produces many
`PGRES_TUPLES_CHUNK` results followed by one `PGRES_TUPLES_OK`.

### Defined edge cases

| Case | Behaviour |
|---|---|
| NULL vs empty string | Distinct — `flags & IsNull` |
| Invalid UTF-8 | Rendered U+FFFD, cell flagged `InvalidEncoding`, never silently mangled |
| Binary-format value | Stored raw, rendered `\x…` with a byte count |
| Value longer than `u32` | Rejected explicitly with an error, never truncated |
| Rows then a fatal error | Rows kept, result state `Partial`, banner plus the error |
| Rows then cancellation | Rows kept, result state `Cancelled(partial)` |
| Cell larger than the activation budget | One row may exceed the work-per-activation budget, but must fit the result and shared storage limits before copying |

## The reactor

`PgSession` is a `QObject` on a database I/O thread owning one `PGconn`. Readiness comes
from `QSocketNotifier`; **deadlines come from `QTimer` only**.

One documented exception: libpq resolves host names inside `PQconnectStartParams`,
which blocks unless `hostaddr` is supplied. A slow resolver stalls the I/O thread and
every session on it. See ADR-0007; moving resolution off the reactor is Phase 1 work.

`PQsocketPoll` is deliberately unused — it blocks, and sessions share a thread, so it
would stall unrelated connections. Note also that `connect_timeout` is ignored when using
`PQconnectPoll`, so the connect deadline is ours to implement.

Two independent channels, because the main query socket must keep being serviced while a
cancel connection has a socket of its own:

```
MainChannel   { fd, readNotifier, writeNotifier, state }
CancelChannel { fd, readNotifier, writeNotifier, state }   // fd changes between polls
```

```
Disconnected
  → Connecting            PQconnectStartParams; loop PQconnectPoll, re-reading PQsocket()
                          each time, arming read or write per POLLING_READING/WRITING,
                          under our own QTimer deadline
  → Initializing          verify client_encoding; apply session GUCs
  → Idle
  → FlushingQuery         PQsendQueryParams; PQflush() until 0, write notifier while it returns 1
  → ReadingResults        PQconsumeInput → while !PQisBusy: PQgetResult; seal and emit chunks
  → Cancelling            PQcancelCreate + PQcancelStart, PQcancelPoll on CancelChannel,
                          re-reading PQcancelSocket() every poll
  → DrainingAfterCancel   PQgetResult until nullptr — always, on every terminal path
  → Failed / Closing / Disconnected
```

Handled explicitly: cancellable connect; write readiness for `PQflush`; drain to `nullptr`
after success, error *and* cancellation; **a successful cancel dispatch does not mean the
query was cancelled** — both dispatch and draining the main channel must finish before
the session is idle. If dispatch takes longer than ten seconds, close the session to
prevent a late cancel from reaching subsequent work. Cancel-after-completion and repeated
cancel are guarded by a monotonic
execution id, with late results dropped by id rather than by state; connection loss
mid-query becoming `Failed` with chunks preserved as `Partial`.

On libpq 14–16 the fallback `PQcancel()` is **blocking** — it opens its own connection.
It runs on `PgBlockingWorker`, never on a reactor thread, holding a `PGcancel` token whose
lifetime is guaranteed until the call returns.
Worker cancel jobs use process-wide unique ids, independent of execution ids, so sessions
sharing a worker cannot consume each other's completion signals.

## Session hosting

`DbIoPool` is bounded: `max(1u, min(2u, hardware_concurrency()))` threads, configurable,
sessions pinned at creation and round-robined across connections. Never one thread per
session — the I/O is event-driven, so a thread per session buys nothing and costs 40
threads for 20 connections.

`SessionHandle` is RAII and move-only and **does not expose `PGconn*`**. libpq forbids
concurrent manipulation of one connection, so the handle posts typed requests to the
session's own thread and receives queued signals back. That constraint is structural.

## Transaction state

The query session is shared between tabs, so a transaction belongs to the **connection**.
`PQtransactionStatus()` is read after every statement and reported as
`CommandSummary::transactionState` — from the server, never inferred from the SQL, which
would be wrong about `DO` blocks, about errors that abort a transaction, and about
anything the client failed to parse. `Failed` is a state of its own: PostgreSQL rejects
everything but `ROLLBACK` with `25P02`, so offering Commit there would be a lie.

Every tab on the connection shows the same indicator, because every one of them is inside
the same transaction. Commit and Roll back go through the ordinary execution queue, so
they wait their turn behind a running statement and report their duration and errors like
anything else.

Read-only stays authoritative across all of this. `default_transaction_read_only = on` is
only a *default*: `BEGIN READ WRITE` overrides it, and so does a later
`SET TRANSACTION READ WRITE` — including against a transaction that was already explicitly
read-only, which is measured against PostgreSQL 13 and 18 rather than assumed. A read-only
connection therefore re-asserts `SET TRANSACTION READ ONLY` after every statement that
leaves a transaction open. The session GUC is skipped *inside* a transaction, where a plain
`SET` would be undone by the `ROLLBACK` anyway, and resumes the moment the session is idle.
Outside a transaction, each statement is wrapped in `BEGIN READ ONLY … COMMIT`, because one
`DO` or `CALL` can otherwise commit and start a writable transaction by itself (ADR-0008).

## Error positions

`PG_DIAG_STATEMENT_POSITION` is 1-based, measured in **characters**, and relative to the
**submitted statement**. Qt editor offsets are **UTF-16 code units into the whole buffer**.
Every execution therefore carries:

```cpp
struct QuerySourceSpan {
    int     editorOffsetUtf16;   // where the submitted text starts in the buffer
    int     editorLengthUtf16;
    QString submittedText;       // exactly what went to the server
};
```

The conversion walks code points across `submittedText`, counts surrogate pairs as two
UTF-16 units, and adds `editorOffsetUtf16`. Newline normalization is applied identically
on submit and on map-back.

## Capabilities versus features

Two mechanisms, no overlap:

* **`Capabilities`** — scalar facts: `serverVersionNum`, `libpqVersionNum`, `chunkedRows`,
  `asyncCancel`, `maxIdentifierLength`, `supportsSchemas`.
* **Feature interfaces** — behavioural extensions, each deriving from `FeatureTag`,
  publicly inherited by the adapter that implements them:

```cpp
template <class T> requires std::derived_from<T, FeatureTag>
T* DatabaseAdapter::feature() noexcept { return dynamic_cast<T*>(this); }
```

Public inheritance matters: a `dynamic_cast` to a private base is inaccessible and returns
null, which would have made every feature invisible. There is no service locator, no
type-index registry and no plugin system. The second adapter is what earns anything more.

## Local state

`WorkspaceStore` is SQLite at `QStandardPaths::AppDataLocation`, WAL, with a busy timeout.
Migrations are forward-only, each in a transaction, with a pre-migration backup taken by
`VACUUM INTO` — never a filesystem copy of a live WAL database, which would be inconsistent.
A `schema_version` newer than the binary is rejected with a clear message rather than opened.

Corruption handling is narrow on purpose: only `SQLITE_CORRUPT` and `SQLITE_NOTADB` count
as corruption. Permission errors, full disks, lock contention and general I/O failures
report the real problem and never rename the user's database. Even on genuine corruption
the move-aside is user-confirmed.

Migrations are forward-only and append-only: schema 2 adds the connection icon column in
its own migration rather than editing schema 1, because every installed copy has already
run migration 1 and will never run it again.

The SQLite `schema_version` governs table shape; a JSON `format_version` rides only on the
opaque blobs the schema cannot describe (`layout_state`, `settings` values).

## Secrets

`LibsecretSecretStore` uses libsecret's **asynchronous** API with `GCancellable`, operation
ids and lifetime-safe callback state. Synchronous calls were rejected: they can block
indefinitely on a locked keyring, a timeout cannot unblock an already-blocked call,
destroying a running `QThread` is unsafe, destroying a joinable `std::thread` terminates
the process, and detaching risks callbacks outliving application state. Asynchronous calls
can simply be abandoned at shutdown, which is exactly what quitting requires.

Passwords reach libpq only through the `PQconnectStartParams` keyword/value array — never
a URI, argv, or the environment.

## Commands

Every user-invocable action is one `app::CommandRegistry` entry: id, title, category,
default shortcut, an enablement predicate and an invocation. The command palette and
window `QAction` shortcuts are generated from that entry. There is no menu bar;
`tests/gui/tst_commandpalette.cpp` checks its absence and verifies that every command
keeps its palette row and action. The header's Commands button invokes the same registry.

Enablement is a predicate, re-asked whenever `contextChanged()` fires (focus, connections,
tabs, execution state). A stored flag would have to be updated from every site that could
change it, and the one site that forgets is the one that leaves Run greyed out with a
connection open. `CommandRegistry::invoke()` is the only gate: disabling the `QAction`
disables its shortcut too, so a greyed menu entry and a dead key are the same fact.

Shortcuts are stored as portable text (`"Ctrl+Shift+P"`) rather than `QKeySequence`:
`bazashi_app` links no Qt GUI, and the shortcut editor of Phase 6 has to persist that form
into the workspace anyway.

The palette ranks with a small dynamic program (`core/Fuzzy`) rather than greedy
subsequence matching, because greedy matching ranks "Copy path" above "Command palette"
for `cp`. Disabled commands are listed, dimmed and unselectable — hiding them would make
an existing command look as though it does not exist.

## Theme

`ThemeManager` parses Omarchy's flat `key = "#rrggbb"` theme file into one `Palette`
struct, from which both the `QPalette` and the generated stylesheet are produced. A
Every stock Omarchy theme is bundled as Omarchy's own `colors.toml`, and Tokyo Night,
Omarchy's default, is the fallback, so the application looks the same on plain Arch,
Ubuntu, GNOME or KDE as it does on Omarchy.

Live reload watches four paths, not one: the theme directory, the directory it resolves
to, its `colors.toml`, and **the parent the theme symlink lives in**. Omarchy switches
theme by replacing `~/.local/state/omarchy/current/theme` (or the older
`~/.config/omarchy/current/theme`), which modifies `current/` and leaves
the old target untouched — watching only the theme directory detects an in-place colour
edit and misses every actual theme switch. That was a real bug, found by
`tests/gui/tst_theme.cpp` performing the symlink replacement the way `ln -sfn` does.
