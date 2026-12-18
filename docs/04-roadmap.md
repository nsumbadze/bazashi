# Roadmap

v0.1 is the vertical slice defined in [`01-mvp-boundary.md`](01-mvp-boundary.md).

The phases below are the order the work was planned in. They are marked with what has
actually shipped, because a roadmap that only ever describes the future stops being read.
An item is **done** when it is reachable from the interface *and* covered by a test that
fails when it is removed — not when the code exists.

## Next milestone — a dependable Omarchy daily driver

Prioritize predictable memory use, privacy, native desktop behavior and installation
before another database engine or graphical schema authoring.

Implemented in the daily-driver hardening branch:

* Export files become owner-only before the first byte is written; permission failure
  and incomplete streaming results preserve the previous destination.
* Remembered SQL editor contents have an independent off switch. History and editor
  persistence explain their separate privacy implications.
* Query results have cumulative row/storage limits and share a live chunk budget across
  connections and queued delivery. Partial results are explicit; cancel completion and
  draining both finish before another statement starts.
* SQL keeps its installed monospace font under the application stylesheet. Commands
  opens from a mouse-accessible header button as well as the keyboard.
* System theme discovery supports current Omarchy state paths and older config paths.

Release acceptance, in order:

1. **Compatibility:** run all gates on PostgreSQL 13 and 18, minimum Qt 6.4 and supported
   compilers; exercise the legacy libpq cancellation path. Local current-toolchain checks
   do not replace this matrix.
2. **Desktop:** verify tiled and floating windows, narrow splits, 100%/125%/150% scaling,
   keyboard and mouse palette use, dialog focus and dismissal, and live light/dark theme
   switching in Hyprland. Keep actual screenshots and describe which cases were run.
3. **Installation:** validate the release build, staged desktop file and icon installation,
   then provide an Arch package with declared Wayland and optional keyring dependencies.
   Test install, upgrade and removal in a clean environment before publishing it.
4. **Daily-use trial:** exercise a large schema, several connections, long queries,
   disconnected servers, locked/unavailable keyring and confidential SQL. Record idle RSS,
   first rows, cancellation latency and event-loop gaps against the performance budgets.
5. **Large-query follow-up:** design server-side fetching/backpressure with transaction
   ownership spelled out. Current chunk caps do not bound libpq buffers or all process RSS.

See [release review](08-release-review.md) for evidence and remaining gaps.

## Phase 1 — daily driver

*The features that turn "it works" into "I use this every day".*

* **done** — Schema-aware autocomplete (`Ctrl+Space`; tables, columns, aliases, keywords)
* **done** — EXPLAIN and EXPLAIN ANALYZE, with per-node self time and estimate error
* **done** — Filtering, sorting and pagination in the grid, including multi-value filters
* **done** — Foreign-key navigation
* **done** — Approximate row counts beside each relation in the tree
* **done** — SQL formatting (`Ctrl+Alt+L`), whitespace and keyword case only
* **done** — Query history browser (`Ctrl+H`), redacted on write, off-switchable, clearable
* not yet — Server-side cursors for genuinely unbounded results
* not yet — Configurable additional query sessions per connection

## Phase 2 — editing

* **done** — Spreadsheet-style cell editing, primary-key qualified
* **done** — Queued changes with the generated SQL shown before it is applied
* **done** — Every statement must affect exactly one row or the whole set rolls back
* not yet — Focused row editor
* **done** — Copy a selection as rows or as INSERT statements

## Phase 3 — moving data

* **done** — CSV and JSON export, with chosen columns, and the whole table or the page
* **done** — SQL INSERT export
* **done** — Pretty export: a text table for reading, measured in terminal columns
* **done** — CSV import, all rows or none, with a column mapping, streamed through
  `COPY … FROM STDIN`
* **done** — Whole-database dump and restore through `pg_dump` / `pg_restore` / `psql`
* **done** — Run SQL file: a large file as one checked transaction, dry run by
  default, statements pipelined. The splitter and the check pass exist (transaction
  control, psql meta-commands, statements that need their own transaction and NUL bytes
  refused with their line), and so does the runner: `app::ScriptRun` on a session of its
  own, through a libpq pipeline (ADR-0014). The panel exists too: "Run SQL file…" opens
  a tab that checks the file, runs it, collapses the log and saves it owner-only, and
  shows the server's notices and warnings with the lines that raised them, and which
  session a stalled run is waiting on. The editor opens and saves `.sql` files, keeps
  their line endings, and switches to a large-file mode that hands a big file to the
  runner
* **done** — Export the results of a SQL file run, one at a time or all at once into a
  folder, one file each
* not yet — Open an export in another application
* not yet — Copy data between databases

## Phase 4 — schema authoring

* Graphical create and alter for tables and columns
* Schema comparison
* **done** (read-only) — Structure view: columns, indexes and constraints
* **done** — Copy DDL: a relation's `CREATE` script from the catalog
* Migration-ready SQL generation

## Phase 5 — connectivity and the second engine

* **done** — SSH tunnels, agent or key file, host keys always checked
* Docker Compose database detection
* **SQLite adapter** — deliberately chosen as the second engine because it is maximally
  different from PostgreSQL in capability, so it will show honestly where the adapter
  boundary is wrong. Only after this does any further abstraction get to exist.
* MySQL/MariaDB

## Phase 6 — customization

* **done** — Built-in themes, so no Omarchy install is required
* **done** — A key reference generated from the command registry (`F1`, `Ctrl+/`, `?`)
* not yet — Shortcut editor over the command registry
* not yet — Saved layouts

## Not scheduled

See [`05-non-goals.md`](05-non-goals.md).
