# 0010 — Transaction state on a shared session

**Status:** Accepted. Supersedes the original decision of this ADR, which deferred manual
transactions entirely; that text is kept below because the reasoning still constrains the
design.

## Decision

Manual transactions are supported. `PQtransactionStatus()` is read after every statement
and reported as `CommandSummary::transactionState`, never inferred from the SQL that was
sent. A connection exposes that state, offers `commit()` and `rollback()`, and announces
every change; the interface shows it on **every tab of the connection** and enables Commit
and Roll back from it.

Two rules make that safe on a session shared between tabs:

1. **The state is per connection, and shown as such.** A transaction one tab opens is one
   every other tab on that connection is inside. That is inherent to sharing a session, so
   it is displayed rather than hidden: the indicator appears on every tab, and quitting
   with one open asks first, because dropping the connection rolls it back.

2. **Read-only stays authoritative.** `default_transaction_read_only = on` is only a
   *default*: `BEGIN READ WRITE` overrides it, and — measured against PostgreSQL 13 and 18
   rather than assumed — so does a `SET TRANSACTION READ WRITE` issued later, even against
   a transaction that was already explicitly read-only. A read-only connection therefore
   re-asserts `SET TRANSACTION READ ONLY` after **every** statement that leaves a
   transaction open, which is the transaction-scoped twin of the session-GUC rule in
   ADR-0008. `tests/integration/tst_transaction.cpp` proves the hole is closed by
   attempting both routes and requiring `25006`.

The session GUC is *not* re-asserted inside an open transaction: a plain `SET` there is
undone by the `ROLLBACK` anyway, so it would be theatre. It resumes the moment the session
is idle, and a test covers that too.

## Why the original decision was made, and why it changed

An earlier revision asserted that "v0.1 executes in autocommit". It cannot: the editor
accepts arbitrary SQL, including `BEGIN;`. Because a connection's query session is shared
between tabs (ADR-0012), a dangling `BEGIN` from tab 1 left the session inside a
transaction that tab 2's statement silently joined — breaking tab isolation and, with
`BEGIN READ WRITE`, the read-only guarantee of ADR-0008.

v0.1 answered that by guaranteeing statement isolation: any non-idle transaction status
after a statement triggered an automatic `ROLLBACK` and an error saying manual transactions
were unsupported. That was the smaller and more honest of the two options *at the time*,
and it was documented as the first item of Phase 1.

Both original hazards are now addressed directly rather than avoided: joining is made
visible instead of impossible, and the read-only hole is closed at the server. The
automatic rollback is gone.

## Cost

A statement run from one tab can be inside a transaction another tab opened. The interface
says so on every affected tab, but it remains a real consequence of one query session per
connection. Per-tab transactions would need a session per tab, which trades a bounded
thread pool and a bounded connection count for an unbounded one; that is not a trade worth
making before someone asks for it.

Read-only connections pay one extra round trip per statement while a transaction is open,
on top of the one they already pay when idle.
