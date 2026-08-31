# 0004 — Secrets in the Secret Service, never in project files

**Status:** Accepted

## Decision

Connection passwords go to the freedesktop Secret Service through libsecret, using its
**asynchronous** API with `GCancellable`. The SQLite workspace stores only a reference.
When no Secret Service is available the application prompts per session and stores nothing.

Passwords reach libpq only through the `PQconnectStartParams` keyword/value array — never
a connection URI, never argv, never the environment.

## Why

A password in a project file is a password in a backup, in a screen share, in a bug
report, and eventually in a repository. There is a system service for this.

Asynchronous rather than synchronous libsecret calls, because synchronous calls can block
indefinitely on a locked keyring and there is **no safe way to abandon one**: a timeout
cannot unblock a call that is already blocked, destroying a running `QThread` is unsafe,
destroying a joinable `std::thread` terminates the process, and detaching risks callbacks
outliving application state. An async call with a `GCancellable` can simply be abandoned,
which is exactly what quitting requires.

Argv and environment are excluded because both are readable by other processes on the
same machine.

## Cost

* Callback-based code with explicit operation ids and lifetime-safe state.
* A hard guarantee against a pathologically broken Secret Service would need helper-process
  isolation. That is noted and deliberately not built for v0.1.
* Verification is regression evidence, not proof: tests generate a unique password at
  runtime and scan `workspace.db`, `-wal`, `-shm`, history, logs and crash output for it.
  That catches regressions; it does not prove a negative, and the documentation says so.

## The guarantee, stated exactly

**bazashi does not persist connection-authentication passwords through its own persistence
APIs.** `ConnectionConfig` has no password field, `WorkspaceStore` has no route for one,
and `tests/gui/tst_credentialpath.cpp` proves it by creating a real PostgreSQL role,
storing its password in the Secret Service, opening a connection with it, writing a
workspace that takes a migration backup, and then scanning every file the workspace owns
plus everything the application logged.

That test replaced one that generated a password and never used it, whose scan was
therefore guaranteed to pass. The lesson is recorded here because the failure mode — a
security test that inspects nothing — is invisible from a green run.

## What this does not cover

Named, because the gap between "we use the keyring" and "this is secure" is where people
get hurt.

* **Secrets the user types into SQL.** A tab containing `CREATE ROLE x PASSWORD 'y'` is
  saved verbatim, as it must be. The workspace is owner-only for exactly this reason.
* **`.pgpass` and other libpq mechanisms.** They work, and they are the user's files, not
  ours.
* **A compromised session.** Anything running as you can ask the Secret Service for the
  same secrets once the collection is unlocked. No client can defend against this.
* **Process memory.** The password is wiped from the libpq keyword/value array when the
  connection parameters are destroyed. This is *best-effort reduction of residual copies*,
  not a guarantee: the password exists as a `QString` between the keyring and that array,
  is copied into the queued call for each of the two sessions, and libpq keeps its own
  copy. It is not a claim about core dumps.
* **Third-party diagnostics.** A core dumped by the kernel, a debugger, or a crash
  reporter is outside what any of this reaches. There is no crash-artifact test, so no
  crash-artifact claim.
* **Transport.** See ADR-0008 and below.

## Transport, precisely

`sslmode` is the user's choice and the default is libpq's `prefer`.

| Mode | What it gives you |
|---|---|
| `disable`, `allow`, `prefer` | May connect **without encryption**, and say nothing when it does |
| `require` | Encrypted, but the server is **not authenticated** — anyone able to redirect the connection can present their own certificate |
| `verify-ca` | Certificate checked against a CA |
| `verify-full` | Certificate checked against a CA **and** the hostname |

The connection dialog warns on the first row for staging and production connections, and
distinguishes `require` from `verify-full` rather than treating them as one thing.
`tests/gui/tst_connectiondialog.cpp` covers all three environments against all six modes.

What is deliberately **not** claimed: with SCRAM the password itself is not sent in the
clear even without TLS. An unencrypted connection exposes the authentication exchange and
every row that follows, which is bad enough without overstating it.

`sslrootcert`, `sslcert` and `sslkey` are **not exposed in the interface**, so `verify-full`
uses libpq's default locations under `~/.postgresql/`. The `extraParameters` mechanism can
already carry them programmatically; there is no UI for it yet.

## Workspace confidentiality

The workspace holds no credentials but does hold hostnames, database names, usernames and
the SQL in open tabs. It, its `-wal`/`-shm` sidecars, its migration backup and any
moved-aside damaged copy are restricted to the owner.

Permissions are only ever **removed**, never granted — an earlier version set an explicit
owner-rwx mask and handed write access back to a directory that had deliberately been made
read-only. The result is verified by re-reading the permissions, because `setPermissions`
can report success on a filesystem that ignores it, and a failure surfaces as a
`confidentialityWarning` on the open result rather than being swallowed.

The containing directory is tightened only when it is this application's own data
directory. A caller can name any path, and changing the permissions of somebody's home
directory because they pointed us at a file inside it is not ours to do.
