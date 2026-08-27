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

## Races that must be handled, not hoped away

* A successful cancel dispatch does **not** mean the query was cancelled. The main channel
  must still produce the terminal result before the session is idle.
* Cancel after completion, and repeated cancel, are guarded by a monotonic execution id.
  Late results are dropped **by id**, not by state.
* Connection loss mid-query becomes `Failed`, with chunks preserved as `Partial`.

## Cost

The state machine is genuinely more code than `PQexec` in a thread. It is also the only
version that supports cancellation, streaming, and shared threads simultaneously.
