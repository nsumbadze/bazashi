# 0009 — Extended protocol, one statement per execution

**Status:** Accepted, pending test confirmation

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

## How the decision is actually confirmed

By tests, not by argument. The integration suite executes `VACUUM`, `CREATE DATABASE`,
`CREATE INDEX CONCURRENTLY`, transaction-control commands, and chunked result streaming
through `PQsendQueryParams`. **If any of those fails, the simple protocol is reinstated and
this ADR is amended with the failing case.** Status stays "pending test confirmation" until
that suite is green.

## Cost

* `PQsendQueryParams` cannot send multiple statements — which is the point, but it does
  mean a future "run script" feature needs a separate path.
* Text containing a literal `$1` is interpreted as a parameter placeholder. With
  `nParams = 0` this produces a clear server error rather than silent misbehaviour.
