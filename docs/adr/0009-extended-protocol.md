# 0009 — Extended protocol, one statement per execution

**Status:** Accepted, confirmed by tests

## Decision

User statements are sent with `PQsendQueryParams(conn, sql, 0, …)` — the extended query
protocol with zero parameters — rather than `PQsendQuery`.

`core::sql::Splitter` still selects *which* statement to send, because "run the statement
under the cursor" requires it regardless.

## Why

The extended protocol **rejects multi-statement text at the server** ("cannot insert
multiple commands into a prepared statement"). That makes the splitter one layer of
defence rather than the only one: a lexer bug can no longer silently execute an extra,
possibly destructive, statement that the user never intended to run.

## A rejected argument, recorded because it was wrong

An earlier revision chose the simple protocol, reasoning that the extended protocol wraps
statements in an implicit transaction block and therefore breaks `VACUUM`,
`CREATE DATABASE` and `CREATE INDEX CONCURRENTLY`.

That reasoning is incorrect. A single extended-protocol execution followed by `Sync` is
not inside a user transaction block — JDBC, which always uses the extended protocol, runs
`VACUUM` this way in autocommit mode routinely.

## How the decision was actually confirmed

By tests, not by argument. `tests/integration/tst_pgexecute.cpp` executes `VACUUM`,
`CREATE DATABASE`, `CREATE INDEX CONCURRENTLY`, transaction-control commands and chunked
result streaming through `PQsendQueryParams`. All of them pass against PostgreSQL 13 and 18.
The implicit-transaction objection was simply wrong.

The same suite confirms the benefit: `SELECT 1; DROP TABLE app.customer` is refused by the
server, and the table is still there afterwards.

Had any of those failed, the simple protocol would have been reinstated and this ADR
amended with the failing case.

## Cost

* The command tag arrives on each *chunk* in chunked-rows mode, carrying that chunk's
  row count, while the terminal `PGRES_TUPLES_OK` carries an empty tag. A summary
  therefore rebuilds the total from rows actually delivered whenever more than one
  result carried a tag, and uses the server's tag verbatim only when exactly one did.
  This was found by a test, not by reading the documentation.
* `PQsendQueryParams` cannot send multiple statements — which is the point, but it does
  mean a future "run script" feature needs a separate path.
* Text containing a literal `$1` is interpreted as a parameter placeholder. With
  `nParams = 0` this produces a clear server error rather than silent misbehaviour.

## Running several statements

A console can run a selection of several statements, or all of them. That does not
change this decision: the splitter divides them and each is sent as its own execution,
one after another, through the same `PQsendQueryParams` path. The server still refuses
multi-statement text, so a splitter bug still produces an error rather than a statement
nobody asked for.
