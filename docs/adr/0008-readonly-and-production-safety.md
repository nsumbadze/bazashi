# 0008 — Read-only: what is enforced, what is advisory, what is authoritative

**Status:** Accepted

## Decision

Three layers, with each one's role stated exactly.

**Enforced — the session.** A read-only connection passes
`options=-c default_transaction_read_only=on` at connect, runs
`SET SESSION CHARACTERISTICS AS TRANSACTION READ ONLY` during initialization, and
**re-asserts `default_transaction_read_only = on` before every user execution**. Writes
fail with SQLSTATE `25006`, from the server, on the normal execution path.

**Advisory — the classifier.** `StatementClassifier` drives confirmation dialogs and
production warnings. It is explicitly **not** a security boundary. `StatementKind::Unknown`
is treated as potentially destructive for confirmation purposes.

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
and documented.

## Production safety as a domain concept

`Environment { Development, Staging, Production }` is a property of a connection, carried
through `SafetyPolicy`, driving accent colour, badge, window title, confirmation thresholds
and the read-only default. It is not a UI checkbox with a colour attached.

## Cost

One extra round trip per execution on read-only connections. Honest documentation that
says "defence in depth" where a competitor's marketing would say "guaranteed".
