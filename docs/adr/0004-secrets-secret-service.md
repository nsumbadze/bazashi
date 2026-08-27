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
