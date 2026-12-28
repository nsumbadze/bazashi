# Security policy

## Supported versions

The latest release and the current `main`. There are no long-term support
branches: a fix lands on `main` and in the next release, and nothing else is
maintained.

## Reporting a vulnerability

Open a **private** advisory through GitHub's *Report a vulnerability* button on
the Security tab. That reaches the maintainers without the report being public
first.

Please do not open a normal issue for a vulnerability. Issues are world-readable
the moment they are created.

What helps most, in order:

1. What an attacker gains, in one sentence.
2. The smallest reproduction you have — a connection configuration, a statement,
   a file, a server that answers in a particular way.
3. The version, or the commit, and the platform.

You will get an acknowledgement within a week. If a report is accepted, the fix
and the advisory are published together. If it is declined, you will be told
why, and you are free to publish.

## What this application is, in security terms

A desktop client that holds database credentials and connects to machines the
user chooses. It has no server, no HTTP surface, no session and no multi-user
state, so whole categories of web-client vulnerability do not apply. What it
does have is a filesystem, a keyring, a network, and a lot of text that came
from somewhere else.

The threat model is therefore:

* **A hostile or compromised database server.** Everything it sends is
  untrusted input: values, column names, comments, error messages, version
  strings, query plans. None of it is interpreted as markup, and none of it is
  concatenated into SQL.
* **Another account on the same machine.** Credentials must not be visible in
  `ps`, in a world-readable file, or in an export nobody meant to share.
* **A network between the client and the server.** TLS is required by default
  for anything off this machine, and an SSH tunnel checks host keys.
* **The user's own mistake.** A statement that would rewrite a production table
  is confirmed; a read-only connection is enforced by the server, not by
  greyed-out buttons.

Explicitly **not** in the threat model: an attacker who already runs code as the
user. They have the keyring, the workspace and the process memory, and no
client-side measure changes that.

## What is guaranteed, and what is not

Guaranteed, and covered by tests that fail if the protection is removed:

* Connection passwords are not written by this application's own persistence.
  They go to the Secret Service, or are held for the session, or are asked for
  each time — the user chooses which.
* Every workspace artifact is created readable by its owner only, and a failure
  to secure one is reported rather than ignored. The process also runs with
  umask 077, which covers files other programs create for it, such as the output
  of `pg_dump`.
* Result exports restrict their temporary file to its owner before writing any
  rows, then replace the destination atomically. Permission failures or incomplete
  results leave an existing destination intact.
* No credential reaches a command line or an environment variable. `pg_dump`
  gets a `PGPASSFILE` created with mode 0600; `ssh` gets no password at all.
* Extra libpq parameters are allowlisted, so a stored configuration cannot
  redirect a connection or weaken its verification.
* Every value the user supplies is a bound parameter. Grid edits are qualified
  by a primary key and must affect exactly one row or the whole set is rolled
  back.
* Text from the server is displayed, never interpreted as markup.
* On a read-only connection every statement runs inside a read-only transaction
  that it cannot leave or make writable, whether it is a query, a `DO` block or a
  procedure call. The server does the refusing.

**Not** guaranteed, and stated plainly because a half-promise is worse than
none:

* History redaction is best-effort. It removes the password forms it knows
  about; no such filter is complete. History can be turned off and cleared.
  Clearing removes it from the database, its write-ahead log and the backups
  taken before a migration. A workspace moved aside as damaged is kept, and so
  are copies made by anything else.
* Remembered SQL editor contents are separate from history and are not redacted.
  Disable both controls in Preferences to prevent automatic SQL persistence.
  Disabling editor persistence removes saved tab entries; clearing entries does
  not securely erase previous journal pages, backups or explicitly saved SQL files.
* Passwords typed into SQL, kept in `.pgpass`, or captured by third-party
  diagnostics are outside this application's control.
* Memory wiping is a best-effort reduction of residual copies. The process turns
  core dumps off for itself, and other processes of the same user cannot attach
  to it, but root can, and memory can be swapped out.
* Read-only means what PostgreSQL means by it. A role with the privileges can
  still, from a read-only transaction, run a program with `COPY … TO PROGRAM`,
  write server-side files, or reach another connection through `dblink`. Only a
  role without those privileges is a real limit.
* `sslmode=require` encrypts but does not authenticate the server. Use
  `verify-full` where you have a CA to verify against.
