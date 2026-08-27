# MVP boundary — v0.1

## Definition of done

1. `bazashi` launches as a native Qt Widgets desktop application.
2. A PostgreSQL connection can be created and tested. **Test connection reports the real
   libpq/server diagnostic, including SQLSTATE when PostgreSQL supplies one.** DNS,
   socket, TLS and local-configuration failures frequently have no SQLSTATE at all;
   claiming one universally would be false.
3. The password is stored in the system Secret Service. SQLite stores only a reference.
4. The sidebar shows schemas and their relations from catalog queries, expanded lazily,
   on a dedicated metadata session.
5. Multiple SQL tabs, each with its own editor, highlighter and result grid.
6. `Ctrl+Return` runs; `Esc` cancels, and the server-side query genuinely dies (`57014`).
7. Results stream as immutable chunks into a GUI-thread model and paint in a virtualized
   table view.
8. The status strip shows queue wait, execution time, total elapsed, row count, and
   errors with SQLSTATE and a correctly mapped caret position.
9. Quit and relaunch restores geometry, splitter sizes, connections, tabs, tab text and
   cursor positions.
10. A read-only connection is enforced at the session level and re-asserted per execution.
11. `Ctrl+Shift+P` opens a command palette over the live command registry.
12. The Omarchy theme is applied automatically with live reload, with a built-in dark
    fallback on other systems.

## Explicitly not in v0.1

* Spreadsheet cell editing and the focused row editor
* **Graphical** DDL authoring — you can of course execute DDL in the SQL editor
* CSV/JSON import and export, SQL dump import and export
* SSH tunnels
* Docker Compose database detection
* Schema-aware autocomplete
* SQL formatting
* EXPLAIN plan visualization
* Schema comparison and migration generation
* Manual transaction control (see below)
* Any database engine other than PostgreSQL

## Deliberate limitations of v0.1

**Manual transactions are unsupported.** The query session is shared between tabs, so a
dangling `BEGIN` from one tab would silently enrol another tab's statement in the same
transaction. v0.1 therefore guarantees statement isolation: after every execution the
transaction status is checked and anything other than idle is rolled back, with a message.
Proper transaction support — visible per-connection state, explicit commit and rollback
commands — is the first item of Phase 1.

**Executions on one connection serialize.** Each connection has one query session and one
metadata session. Two tabs on the same connection queue; the UI shows the waiting state
rather than hiding it.

**Host-name resolution blocks the I/O thread.** libpq resolves names inside
`PQconnectStartParams`, and its documentation states that non-blocking connect
requires `hostaddr`. A slow resolver therefore stalls the sessions sharing that
thread. Everything after resolution is fully non-blocking.

**Results are memory-resident.** Server-side cursors for genuinely unbounded results are
Phase 1 work.

## Introspection scope

Listed with their kind: ordinary tables, partitioned tables, views, materialized views,
foreign tables. Behind a toggle: TOAST tables and system schemas. Phase 1: sequences,
composite types, functions, extensions.
