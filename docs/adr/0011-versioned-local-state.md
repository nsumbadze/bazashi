# 0011 — Versioned workspace and settings

**Status:** Accepted

## Decision

* SQLite `schema_version` governs table shape. Migrations are forward-only, each wrapped
  in a transaction.
* A JSON `format_version` rides **only** on the opaque blobs the schema cannot describe:
  `layout_state` and `settings` values.
* Pre-migration backups are taken with **`VACUUM INTO`** (falling back to `sqlite3_backup`).
* A `schema_version` newer than the running binary is **rejected with a clear message**,
  never opened.
* Only `SQLITE_CORRUPT` and `SQLITE_NOTADB` are treated as corruption.

## Why

Two version numbers because they solve different problems: the schema version describes
tables the migration system can reason about, while the format version describes serialized
payloads it cannot. Putting a `format_version` on every row would be noise; omitting it from
blobs would make them unmigratable.

**`VACUUM INTO` rather than a file copy** because the database runs in WAL mode. Copying
`workspace.db` while it is open captures a file whose recent commits live in `-wal` — an
inconsistent backup that looks fine until it is needed.

**Narrow corruption handling** because the failure modes are not interchangeable. A
read-only filesystem, a full disk, a lock conflict or a general I/O error are all recoverable
conditions with real explanations; renaming the user's workspace aside in response would
destroy their state in order to "fix" a full disk. Even on genuine corruption the move-aside
is user-confirmed, not automatic.

## Cost

Migrations must be written and tested in order, including a test that a future version is
refused. `VACUUM INTO` costs a full rewrite of the database at migration time — acceptable
for a file measured in megabytes.
