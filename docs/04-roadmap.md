# Roadmap

v0.1 is the vertical slice defined in [`01-mvp-boundary.md`](01-mvp-boundary.md).
Everything below comes after it.

## Phase 1 — daily driver

The features that turn "it works" into "I use this every day".

* **Manual transaction control** with visible per-connection state and explicit commit
  and rollback commands. This is first because v0.1 deliberately forbids it.
* Schema-aware autocomplete
* SQL formatting
* EXPLAIN and EXPLAIN ANALYZE, with timings surfaced
* Filtering, sorting and pagination in the grid
* Foreign-key navigation
* Query history browser
* Server-side cursors for genuinely unbounded results
* Configurable additional query sessions per connection

## Phase 2 — editing

* Spreadsheet-style cell editing
* Focused row editor
* Queued changes with the generated SQL shown before it is applied
* Preview of affected rows before a write

## Phase 3 — moving data

* CSV and JSON import and export
* SQL dump import and export
* Open an export in another application
* Copy data between databases

## Phase 4 — schema authoring

* Graphical create and alter for tables and columns
* Schema comparison
* Migration-ready SQL generation

## Phase 5 — connectivity and the second engine

* SSH tunnels
* Docker Compose database detection
* **SQLite adapter** — deliberately chosen as the second engine because it is maximally
  different from PostgreSQL in capability, so it will show honestly where the adapter
  boundary is wrong. Only after this does any further abstraction get to exist.
* MySQL/MariaDB

## Phase 6 — customization

* Shortcut editor over the command registry
* Appearance settings beyond the automatic theme
* Saved layouts

## Not scheduled

See [`05-non-goals.md`](05-non-goals.md).
