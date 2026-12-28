# 0008 — Read-only: what is enforced, what is advisory, what is authoritative

**Status:** Accepted

## Decision

Three layers, with each one's role stated exactly.

**Enforced — the session.** A read-only connection passes
`options=-c default_transaction_read_only=on` at connect, runs
`SET SESSION CHARACTERISTICS AS TRANSACTION READ ONLY` during initialization, and
**re-asserts `default_transaction_read_only = on` before every user execution** while the
session is idle. The statement then runs **inside `BEGIN READ ONLY … COMMIT`**. In a
transaction the user opened themselves it is not wrapped again; the client sends
`SET TRANSACTION READ ONLY` after every statement that leaves a
transaction open (see ADR-0010 — `BEGIN READ WRITE` and a later `SET TRANSACTION READ
WRITE` both defeat the session GUC on its own). Writes fail with SQLSTATE `25006`, from the
server, on the normal execution path.

**Advisory — the classifier.** `core::sql::classify` drives confirmation dialogs and
production warnings through `app::SafetyPolicy`. It is explicitly **not** a security
boundary. `StatementKind::Unknown` is treated as destructive for confirmation purposes.

The prompts are deliberately rare, because a prompt people dismiss unread protects nothing:
development asks only about the two accidents — an `UPDATE`/`DELETE` with no `WHERE`, and
`DROP`/`TRUNCATE` — plus `EXPLAIN ANALYZE` of a write, which runs the statement it claims
to be planning. Staging adds nothing beyond those. Production asks about anything that is
not a read, which is what the connection dialog tells the user it will do. A read-only
connection asks about nothing at all: the server refuses the write either way, so the
prompt would have one possible outcome.

**Authoritative — the database role.** Only a read-only role is a real guarantee. The
connection dialog says so when read-only is ticked, and so does this document.

## Why the classifier is not the boundary

A hand-written SQL classifier will eventually misjudge multiple statements, data-modifying
CTEs, `DO`, `CALL`, side-effecting functions, `COPY`, transaction control, `SET`,
dollar-quoted bodies, nested comments, and any syntax added after it was written. Every
one of those is a silent write on a connection the user marked read-only.

An earlier revision of this design had the classifier refusing writes *and* an integration
test expecting `25006` from the server. Both cannot be true on the same path — the test
would never have reached the server. Removing the classifier from the boundary removes the
contradiction and the false confidence together.

## Why per-execution re-assertion

`SET SESSION CHARACTERISTICS` sets a default that the session may override. A user who
runs `SET default_transaction_read_only = off` in the editor would otherwise silently keep
write access for every subsequent statement. Re-asserting before each execution closes
that, at the cost of one extra round trip on read-only connections. That cost is accepted
and documented. The wrapper below makes it the second line rather than the only one.

## Why every statement gets a transaction

The GUC decides how a transaction *starts*. Outside a transaction block, one `DO` or `CALL`
may commit and start several, and call `SET TRANSACTION READ WRITE` at the top of the next
one. That is a write in a single statement, and nothing the client does between statements
can see it. Inside an explicit block PostgreSQL refuses the inner `COMMIT` with `2D000`, and
refuses to make the transaction writable once the block is running.

Whether the user's own statement was a `BEGIN` is read from the server's command tag, never
from the text. If it was, the transaction is left open and is theirs. Otherwise the client
ends it: `COMMIT` on success, so that a `SET` survives, and `ROLLBACK` after an error.

What this costs: statements that cannot run in a transaction block — `VACUUM`,
`ALTER SYSTEM`, `DISCARD ALL`, `COMMIT PREPARED` — fail with `25001` on a read-only
connection, and so does a procedure that commits. PostgreSQL would have let some of them run
in read-only mode. The error says why, and to turn read-only off.

**Still not covered, because PostgreSQL does not count it as writing:** what a read-only
transaction may do anyway. That includes `COPY … TO PROGRAM` and server-side files,
functions in untrusted languages, `dblink` and anything else that opens a connection of its
own, and `pg_terminate_backend`. Those are limited by the role's privileges, which is the
next layer.

The metadata session is not wrapped. It runs only this application's own single `SELECT`s.

## Production safety as a domain concept

`Environment { Development, Staging, Production }` is a property of a connection, carried
through `SafetyPolicy`, driving accent colour, badge, window title, confirmation thresholds
and the read-only default. It is not a UI checkbox with a colour attached.

## Cost

Three extra round trips per execution on read-only connections: the GUC, `BEGIN` and
`COMMIT`. Honest documentation that
says "defence in depth" where a competitor's marketing would say "guaranteed".
