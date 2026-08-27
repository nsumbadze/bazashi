# 0006 — Immutable result chunks, GUI-thread accumulation

**Status:** Accepted

## Decision

The I/O thread builds a `ResultChunk`, **seals it**, and emits
`std::shared_ptr<const ResultChunk>` through a queued signal. The GUI-thread
`ResultTableModel` owns the accumulated vector of chunks and mutates it only on its own
thread, inside `beginInsertRows`/`endInsertRows`.

Column metadata is a **separate `ResultStarted` event**, not part of the first chunk.

## Why

The rejected design was one growing `ResultSet` shared with the UI as
`shared_ptr<const>`. That supports either one immutable result delivered at the end, or
repeated snapshots that copy the growing vectors — but not incremental UI updates while
the producer keeps mutating. Qt also requires model mutation to happen on the model's own
thread. Sealed chunks give streaming *and* immutability with exactly one pointer crossing
the boundary.

Separate `ResultStarted`, because metadata attached to "the first chunk" has nowhere to
live when a query returns zero rows — the alternative is inventing an empty chunk purely
to carry headers.

## Consequences that had to be defined

* **Logical results are counted by terminal status and command tag, never by `PGresult`
  count** — in chunked mode one statement legitimately yields many `PGRES_TUPLES_CHUNK`
  results followed by one `PGRES_TUPLES_OK`.
* **Rows then a fatal error**: rows already delivered are kept, state becomes `Partial`.
  PostgreSQL can and does deliver rows before a later fatal result; discarding them would
  throw away work the user waited for.
* **Activation budget**: at most 2000 rows / 1 MiB converted per notifier activation,
  then yield to the event loop. The partially consumed `PGresult` is retained across
  continuations, and a **single cell larger than the budget is an explicit exception** —
  otherwise one wide value would deadlock the loop.

## Cost

Row lookup is an `upper_bound` over a prefix-sum index rather than a direct index. Chunk
granularity is visible in the model's insert notifications. Both are cheap next to
correctness.
