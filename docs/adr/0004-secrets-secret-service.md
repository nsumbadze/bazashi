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

## What this does not protect against

Stated because the gap between "we use the keyring" and "this is secure" is where people
get hurt.

* **A compromised session.** Anything that can run as you can ask the Secret Service for
  the same secrets, once the collection is unlocked. That is true of every client using
  this mechanism; there is no defence at this layer.
* **Memory.** The password is wiped from the libpq parameter array when the connection
  parameters are destroyed, but it exists as a `QString` between the keyring and that
  array, and Qt's implicit sharing means we cannot guarantee every copy is gone.
* **The workspace file.** It holds no credentials, but it does hold hostnames, database
  names, usernames and the SQL in open tabs. It and its `-wal`/`-shm` sidecars are
  restricted to the owner; permissions are only ever removed, never granted, so a
  deliberately read-only directory stays read-only.
* **Transport.** See ADR-0008: `sslmode` is the user's choice, and the default `prefer`
  falls back to plaintext without saying so. The connection dialog warns when a staging or
  production connection is set to a mode that allows an unencrypted connection, but the
  warning is advice, not enforcement.
* **Certificate material.** `sslrootcert`, `sslcert` and `sslkey` are not exposed in the
  interface, so `verify-full` uses libpq's default locations (`~/.postgresql/`). A custom
  CA cannot be configured yet.
