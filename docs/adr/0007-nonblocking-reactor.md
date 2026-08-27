# 0007 — A strictly non-blocking libpq reactor

**Status:** Accepted

## Decision

`PgSession` drives `libpq` with `QSocketNotifier` for readiness and `QTimer` for
deadlines. **No blocking call ever runs on a database I/O thread.**

Specifically:

* `PQconnectStartParams` + `PQconnectPoll`, not `PQconnectdbParams`.
* Both a **read and a write** notifier, because `PQflush` needs write readiness.
* The socket descriptor is re-read from `PQsocket()` after every `PQconnectPoll`, and
  from `PQcancelSocket()` after every `PQcancelPoll` — both can change between polls.
* Separate `MainChannel` and `CancelChannel` notifier/state objects, because the main
  query socket must keep being serviced while a cancel connection has its own socket.
* `PQgetResult` is drained to `nullptr` on **every** terminal path.
* `PQsocketPoll` is **not used**: it blocks, and sessions share a thread, so it would
  stall unrelated connections.
* On libpq 14–16 the fallback `PQcancel()` blocks (it opens its own connection), so it
  runs on `PgBlockingWorker`, never on a reactor thread.

## Why

Sessions share I/O threads (ADR-0012). A single blocking call therefore does not stall one
connection — it stalls every connection assigned to that thread. That turns an
implementation detail into a user-visible freeze in unrelated tabs.

The earlier design of "one read notifier around `PQconsumeInput`" was not sufficient for
non-blocking operation: after `PQsendQueryParams` the output buffer must be flushed, and
`PQflush` returning 1 means "wait for writability", which needs a write notifier.

`connect_timeout` is **ignored** when using `PQconnectPoll`, so the connect deadline is
ours to implement with a `QTimer`. Nothing in libpq will do it for us.

## One thing that *does* still block, stated rather than hidden

libpq resolves host names inside `PQconnectStartParams`. Its own documentation is
explicit that `PQconnectStart`/`PQconnectPoll` avoid blocking only if the `hostaddr`
parameter is used to prevent DNS queries. A slow or unreachable resolver therefore
stalls the I/O thread -- and every session sharing it -- for the duration of the lookup.

This is a real hole in the "nothing blocks" claim and is recorded rather than papered
over. Two consequences follow:

* A host name that does not resolve fails **synchronously**, from
  `PQconnectStartParams`, before the state machine has left `Disconnected`. An early
  version of `failOpen` inferred "an open is in flight" from the state and silently
  swallowed exactly this error; `PgSession` now tracks it with an explicit flag, and
  an integration test covers the unresolvable-host path.
* Resolving names on a helper thread, or passing `hostaddr` for already-resolved
  hosts, is Phase 1 work. It is listed in the known limitations rather than implied
  to be solved.

## Races that must be handled, not hoped away

* A successful cancel dispatch does **not** mean the query was cancelled. The main channel
  must still produce the terminal result before the session is idle.
* Cancel after completion, and repeated cancel, are guarded by a monotonic execution id.
  Late results are dropped **by id**, not by state.
* Connection loss mid-query becomes `Failed`, with chunks preserved as `Partial`.
* **Closing a connection cancels first.** `PQfinish` alone does not stop a running
  query: PostgreSQL only notices a disconnected client the next time the backend
  tries to write, so `SELECT pg_sleep(30)` keeps a backend busy for thirty seconds
  after the user has quit. A `PGcancel` token is self-contained and stays valid after
  `PQfinish`, so close hands one to the blocking worker and forgets about it. Found by
  a test that saw a leftover backend, not by review.

## Cost

The state machine is genuinely more code than `PQexec` in a thread. It is also the only
version that supports cancellation, streaming, and shared threads simultaneously.
