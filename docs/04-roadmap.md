# Roadmap

v0.1 is the vertical slice defined in [`01-mvp-boundary.md`](01-mvp-boundary.md).

The phases below are the order the work was planned in. They are marked with what has
actually shipped, because a roadmap that only ever describes the future stops being read.
An item is **done** when it is reachable from the interface *and* covered by a test that
fails when it is removed — not when the code exists.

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
* **done** — CSV import, all rows or none, with a column mapping
* **done** — Whole-database dump and restore through `pg_dump` / `pg_restore` / `psql`
* not yet — Open an export in another application
* not yet — Copy data between databases

## Phase 4 — schema authoring

* Graphical create and alter for tables and columns
* Schema comparison
* **done** (read-only) — Structure view: columns, indexes and constraints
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
