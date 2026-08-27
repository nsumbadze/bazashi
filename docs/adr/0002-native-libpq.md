# 0002 — Native libpq, not QtSql

**Status:** Accepted

## Decision

PostgreSQL access goes through `libpq` directly. `QtSql` is not used for database access.

## Why

The product's defining features are precisely the ones `QtSql` abstracts away:

* **Real cancellation.** `QtSql` has no cancel. `PQcancelCreate`/`PQcancel` do.
* **Streaming results.** `QtSql`'s model fetches rows on its own terms; chunked-rows and
  single-row modes let us control memory and time-to-first-row.
* **Accurate errors.** `PG_DIAG_SQLSTATE` and `PG_DIAG_STATEMENT_POSITION` give an error
  code and a caret position. `QSqlError` gives a string.
* **Asynchronous execution** that never blocks a thread, via `PQsendQueryParams` plus
  socket readiness.
* **Type fidelity.** Raw bytes plus type OIDs, rather than a `QVariant` conversion we
  did not choose.

Using `QtSql` would mean building the interesting half of the product around a layer that
exists to hide it.

## Cost

Manual memory management of `PGconn` and `PGresult` (handled by RAII wrappers), a state
machine we own (ADR-0007), and a per-engine implementation cost for each future adapter.
That cost is accepted: the adapter boundary is the point.
