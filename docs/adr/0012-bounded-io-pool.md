# 0012 — Bounded database I/O pool

**Status:** Accepted

## Decision

Database sessions are **event-driven objects, not threads**. They are hosted on a bounded
pool of I/O threads — `max(1u, min(2u, hardware_concurrency()))` by default, configurable —
and pinned to a thread at creation.

Each connection owns one **query** session and one **metadata** session.

`SessionHandle` is RAII, move-only, and **does not expose `PGconn*`**.

## Why

The rejected design gave each session its own `QThread`. With two sessions per connection,
twenty open connections would mean forty threads — for I/O that is already non-blocking and
therefore spends essentially all its time idle in an event loop. Threads are not the unit of
work here; sockets are.

Two sessions per connection, because schema browsing must not queue behind a running query.
That is the single most common way a database client feels broken.

`SessionHandle` withholds the raw pointer because libpq forbids concurrent manipulation of
one connection. A handle that returned `PGconn*` would make that rule a documentation
problem; withholding it makes the rule structural.

## Consequences the UI must show

Two tabs on the same connection **serialize**. The second execution enters a `Queued` state,
and the UI displays it with a cancel affordance rather than looking hung. `Esc` on a queued
tab removes the request from the queue and sends **no** PostgreSQL cancel — the server has
never seen the statement.

Configurable additional query sessions per connection are Phase 1 work.

## Cost

Sharing a thread means one badly behaved session can delay its neighbours, which is exactly
why ADR-0007 forbids blocking calls and bounds the work done per notifier activation.
