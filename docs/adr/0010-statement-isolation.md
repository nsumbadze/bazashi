# 0010 — Statement isolation on a shared session

**Status:** Accepted

## Decision

v0.1 guarantees that no transaction state persists between executions. After every
execution `PQtransactionStatus()` is checked; anything other than `PQTRANS_IDLE` triggers
an automatic `ROLLBACK` and the status strip reports that manual transactions are not
supported in this version.

## Why

An earlier revision simply asserted that "v0.1 executes in autocommit". It cannot: the
editor accepts arbitrary SQL, including `BEGIN;`.

Because a connection's query session is **shared between tabs** (ADR-0012), a dangling
`BEGIN` from tab 1 would leave the session inside a transaction that tab 2's statement then
silently joins. That breaks tab isolation, breaks the autocommit claim, and — with
`BEGIN READ WRITE` — weakens the read-only guarantee of ADR-0008.

Two options existed: implement transaction support properly with visible per-connection
state and explicit commit/rollback, or guarantee isolation and defer transactions. The
second is far smaller for v0.1 and is honest about what it does.

## Cost

Users cannot run multi-statement transactions in v0.1. This is stated in the MVP boundary
and surfaced in the UI when it happens, rather than being discovered. Proper transaction
support is the first item of Phase 1.
