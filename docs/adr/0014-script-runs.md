# 0014 — A script run gets a session of its own

**Status:** Accepted, pending the integration and performance runs against PostgreSQL 13 and 18

## Decision

Run SQL file opens a **third session** for the run, on the same `DbIoPool`, to the same
target (through the SSH tunnel when there is one, via `Connection::sessionTarget()`), and
closes it when the run ends. The connection's query and metadata sessions are untouched.

The runner owns the transaction. It sends `BEGIN` itself and ends with `ROLLBACK` (a dry
run, the default) or `COMMIT` (only when every statement succeeded). A file that would end
that transaction early is refused before anything is sent, with its line number.

Statements go one at a time over the extended protocol (ADR-0009), through a **libpq
pipeline**: windows of up to 256 statements or 4 MiB, each ending in a sync, with two
windows in flight.

## Why a separate session

A run holds a transaction open for as long as the file takes, which for a 200,000-statement
migration is minutes. On the query session that would queue every tab on the connection
behind it (ADR-0012) and mix the run's transaction state with the editor's (ADR-0010). The
metadata session must not be used either: a schema refresh would queue behind the run.

A pipeline also leaves libpq in a mode that the rest of `PgSession` does not expect. Keeping
it on a session that nothing else uses means it never has to.

## Why a pipeline

`psql -1 -f` waits for every statement before sending the next. Over a 2 ms link that is
400 seconds of waiting for 200,000 statements, whatever the server does. A pipeline pays one
round trip per window instead.

## What the pipeline must get right

* **Nothing beyond the first window until `BEGIN` is confirmed.** In pipeline mode a
  statement outside a transaction block commits at the next sync. If `BEGIN` failed and a
  second window were already in flight, its statements would be saved one by one.
* **`PQtransactionStatus()` is meaningful only with nothing in flight.** It answers
  `ACTIVE` while libpq has commands queued. It is read at the first sync, where only one
  window can be out, and before `COMMIT`/`ROLLBACK`, which waits for everything. A
  transaction found missing there is reported as *ended partway*, never as committed.
* **Row mode is chosen per command.** libpq applies chunked or single-row mode to the
  command at the head of its queue, so the runner sets it after each send, after each
  terminating `NULL` and after each sync. A `SELECT` inside a script keeps 1,000 rows; the
  rest are read and discarded.
* **A lost connection after `COMMIT` was sent is *unknown*,** not failed and not saved. A
  wrong answer either way is worse than saying so.
* **Cancel waits for the cancel.** `ROLLBACK` is sent only after the cancel request has
  been delivered and everything in flight answered, so a late cancel cannot land on it. If
  `ROLLBACK` itself fails, the session is closed, which ends the transaction on the server.

## Read-only

A read-only connection runs only as a check. The runner opens `BEGIN READ ONLY` and runs a
`SELECT 1` before anything from the file: after the first query PostgreSQL refuses
`SET TRANSACTION READ WRITE` with 25001, so a script cannot upgrade its own transaction and
no per-statement re-assertion is needed. Writes fail with 25006. As with ADR-0008, the
server is the authority; the refusal of Commit in the UI is a courtesy.

## The file

The file is read twice: once by the check pass on a worker thread, and again during the
run by a reader thread that answers the session's requests for input directly, so no
statement passes through the GUI thread. The run refuses a file whose size or modification
time changed since the check, and the reader checks again at the end of the file before
sending the last batch. Refusals are re-applied during the run: the file is trusted for
nothing between the two passes.

## Cost

One more server connection per run, and its authentication. A connection that prompts for
its password every time prompts again for the run. A run outlives nothing: closing the
connection removes the tunnel the run's session rides on, and the server rolls back.
