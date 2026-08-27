# 0003 — SQLite C API for application metadata

**Status:** Accepted

## Decision

Workspace, connections, tabs, layout, history and settings live in a SQLite database
accessed through the **SQLite C API directly**, not through `QtSql`'s SQLITE driver and not
in JSON or INI files.

## Why

A database over a config file, because the data is relational (connections have tabs,
tabs have history), it needs atomic multi-row updates on quit, it needs to survive a crash
mid-write, and it will need migrations.

The C API over the Qt driver, because it gives direct control of WAL mode, busy timeout,
`VACUUM INTO` for backups, and precise error codes — `SQLITE_CORRUPT` versus
`SQLITE_IOERR` is the difference between "move the file aside" and "tell the user their
disk is full" (see ADR-0011). It also removes a runtime plugin from deployment. The
wrapper is a few hundred lines of RAII.

## Cost

Hand-written prepared-statement code. Mitigated by small owning wrappers over `sqlite3`
and `sqlite3_stmt` that everything else uses.
