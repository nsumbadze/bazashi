# AGENTS.md — project rules for bazashi

Read this before changing anything. These rules are not style preferences; several
of them exist because violating them produces silent data-safety or threading bugs.

## Commands

```sh
cmake --preset dev                       # configure (exports compile_commands.json)
cmake --build --preset dev               # build
ctest --preset dev -L unit               # unit tests: no database, no display
ctest --preset dev -L gui                # GUI tests (runs offscreen)
docker compose -f docker/docker-compose.yml up -d      # test databases (PG 13 + PG 18)
BAZASHI_TEST_PG_DSN="postgresql://bazashi:bazashi@127.0.0.1:55432/bazashi_test" \
  ctest --preset dev -L integration      # integration tests
ctest --preset dev -L perf               # performance budgets
tools/format.sh                          # apply clang-format
tools/format.sh --check                  # verify formatting (what CI runs)
tools/tidy.sh                            # clang-tidy over compile_commands.json
```

## Non-negotiable rules

1. **Keep the tree compiling and its tests green after every meaningful step.**
   A commit that does not build is a broken commit.
2. **Never claim something works unless you ran the check that proves it.**
   If you did not run the tests, say you did not run the tests.
3. **Do not skip verification silently.** If a check cannot run in this
   environment, say which one and why.

## Layering — enforced by CMake linkage, not by convention

```
core   →  no Qt GUI, no libpq, no sqlite. Pure logic. Unit-testable in isolation.
db     →  libpq. Knows nothing about ui/.
app    →  sqlite, libsecret, orchestration. Knows nothing about widgets.
ui     →  Qt Widgets. Never includes <libpq-fe.h>. Never touches a PGconn.
```

If you need to reach across a boundary, the design is wrong — fix the design.
`bazashi_core` links only `Qt6::Core`. `bazashi_ui` does not link libpq.

## Threading rules

* `PGconn` is touched **only** on the I/O thread that owns its `PgSession`.
  libpq forbids concurrent manipulation of one connection. `SessionHandle` deliberately
  does not expose the pointer — do not add an accessor.
* **Nothing blocking runs on a database I/O thread.** No `PQexec`, no `PQcancel`,
  no `PQsocketPoll`, no synchronous libsecret call. Sessions share threads, so one
  blocking call stalls unrelated connections. Blocking work goes to `PgBlockingWorker`.
  The one documented exception is libpq's own host-name resolution inside
  `PQconnectStartParams`; see ADR-0007. Do not add a second exception.
* **A QObject member that is not parented does not follow `moveToThread`.** Only
  children move. An unparented `QTimer` member keeps the affinity of whatever
  thread constructed it, and every `start()` from the object's real thread then
  fails with "Timers cannot be started from another thread" -- a warning, not an
  error, so the timer just never fires. Parent QObject members to `this`.
* Tests that touch threading call `QTest::failOnWarning()` in `init()`, not in
  `initTestCase()`: Qt resets the policy after every test function.
* Qt models are mutated **only on the thread that owns them** (the GUI thread).
  Result data crosses threads as `std::shared_ptr<const ResultChunk>` — an immutable,
  already-sealed object. Never hand the GUI a container the producer still writes to.
* Every `PQgetResult` loop drains to `nullptr` before the session returns to `Idle`,
  on success, on error, and on cancellation. A connection that is not drained is unusable.

## Safety rules

* **bazashi does not persist connection-authentication passwords through its own
  persistence APIs.** Not in SQLite, not in config files, not in logs, not in argv, not in
  the environment. They go to the Secret Service and reach libpq only through the
  `PQconnectStartParams` keyword/value array. Stated this precisely because "passwords
  never touch disk" is indefensible: a user can save SQL containing a password literal,
  and `.pgpass` is a file. See ADR-0004.
* **A security test that does not exercise the thing it protects is worse than none.** The
  password-persistence test once generated a password and never used it, so its scan of the
  workspace was guaranteed to pass. Any test of this kind must be shown to fail when the
  protection is removed — do that, and say so in the commit.
* **`core::sql::classify` is advisory.** It drives confirmation dialogs through
  `app::SafetyPolicy`. It is *not* a security boundary and must never be the thing
  standing between a read-only connection and a write. Read-only is enforced by the server.
* **Confirmations are valuable only while they are rare.** Development prompts for nothing
  but the two accidents (unqualified write, DROP/TRUNCATE) plus `EXPLAIN ANALYZE` of a
  write; production prompts for anything that is not a read. Widening the net trains people
  to dismiss the dialog unread, which is worse than not having one.
* **Read-only is enforced at two scopes, not one.** The session GUC when idle, and
  `SET TRANSACTION READ ONLY` after every statement that leaves a transaction open —
  `BEGIN READ WRITE` and a later `SET TRANSACTION READ WRITE` both defeat the GUC alone.
  Never weaken either without a test that tries both routes and demands `25006`.
  Outside a transaction each statement also runs inside `BEGIN READ ONLY … COMMIT`, since
  one `DO` or `CALL` can commit and start a writable transaction by itself. Whether the
  user's statement was a `BEGIN` comes from the command tag, not from the text.
* **Transaction state comes from `PQtransactionStatus()`, never from the SQL.** Parsing
  for `COMMIT` would be wrong about `DO` blocks, about errors that abort a transaction,
  and about anything the splitter failed to parse.
* **Destructive-looking defaults lose.** `StatementKind::Unknown` is treated as
  destructive for confirmation purposes: a guess that fails open is not a safety feature.
* Query history is redacted conservatively and can be disabled. Redaction is
  best-effort by construction; do not write documentation implying it is complete.

## Commands and enablement

* **Every user-invocable action goes through `app::CommandRegistry`.** Menus, the
  palette and the shortcut belong to one entry; a `QAction` wired straight to a
  slot is invisible to the palette, and `tests/gui/tst_commandpalette.cpp` fails
  when the menu bar and the registry disagree.
* **Enablement is a predicate, never a stored flag.** `Command::isEnabled` is
  re-asked whenever `CommandRegistry::contextChanged()` fires. Emit it when
  focus, connections, tabs or execution state move — the failure mode of a flag
  is Run staying greyed out with a connection open.
* **`CommandRegistry::invoke()` is the only gate.** Disabling the `QAction`
  disables its shortcut too, so a greyed menu entry and a dead key stay the same
  fact.
* **Never edit a shipped migration.** Every installed workspace has already run it and
  never will again; a new column means a new migration and a bumped
  `WorkspaceStore::kSchemaVersion`, with a test that opens a file at the old version.
* **Preferences go through `app::Settings`, never `WorkspaceStore::setting()` directly.**
  A key typed at a call site is a preference that silently reverts to its default, and a
  default written at each call site is several defaults that drift apart. Every value is
  range-checked on the way in *and* on the way out: a workspace can hold anything.
* **There is no menu bar.** Every command becomes a window `QAction` (for its shortcut)
  and a palette row (for discovery). Do not add a `QMenuBar`; a test asserts its absence
  and asserts that no command lost its shortcut or its palette row.
* **Styling a Qt subcontrol suppresses the base style's drawing of it.** Once you write a
  `QComboBox::drop-down` or `QCheckBox::indicator` rule, the arrow and the tick are gone
  unless the sheet supplies `image: url(...)`. There is no colour property for them. Use
  `ui::StyleAssets`, which renders them from the live palette, and bump `kAssetVersion`
  when you change a drawing — the cache is keyed on colours, so a new drawing in the same
  theme would otherwise never reach an existing installation. `tst_theme` fails if the
  sheet references an image that is missing or blank.
* **Anything the platform style draws for us is a bug waiting to be seen.** The floppy
  disk on Save, the red cross on Cancel and the boxed +/- in the tree all came from there.
  `ui::AppStyle` overrides those primitives; extend it rather than tolerating them.
* **This machine's Qt is far newer than the supported minimum (6.4).** An API added
  after 6.4 compiles here and fails for every user on the minimum — `QByteArrayView::left()`
  did exactly that and broke all ten CI jobs while every local check passed. Check the "This
  function was introduced in Qt X.Y" line in the docs before using anything unfamiliar, and
  prefer a constructor or an older equivalent when in doubt.
* **Run `./tools/qt-compat.sh` before pushing.** It is a blocklist of APIs newer than
  Qt 6.4, seeded from every one CI has caught. When CI finds another, add it there in the
  same commit as the fix — the entry costs a line and saves the next person a four-minute
  round trip.
* **`cmake --preset ci` is the build that matters; `dev` is not.** `dev` has no `-Werror`,
  so warnings that fail CI are invisible in the default workflow. Run the `ci` preset before
  claiming a change is portable.
* **Never name a font you have not checked is installed.** `ui::Typography::shared()`
  resolves against `QFontDatabase::families()`; a missing family becomes a silent Qt
  substitution, which is how an application looks different for everyone but its author.
  The same goes for Nerd Font glyphs: check `monoHasNerdGlyphs` before drawing one.
* Shortcuts are stored as portable text (`"Ctrl+Shift+P"`), not `QKeySequence`:
  `bazashi_app` links no Qt GUI, and the shortcut editor will persist that form.

## Code conventions

* **C++20**, not 23. Nothing here needs a C++23 feature, and asking for one broke the
  Clang 17 job: with libstdc++ 14 in C++23 mode it fails inside `<utility>` on code GCC 13
  accepts. This machine has GCC 16 — do not let that mislead you. Raise the standard only
  when a feature actually needs it, and check both supported compilers when you do.
* Every source file starts with `// SPDX-License-Identifier: GPL-3.0-or-later`.
* RAII for every resource. `PGconn`, `PGresult`, `sqlite3`, `sqlite3_stmt`, `GCancellable`
  all have owning wrappers already — use them, do not hand-roll another.
* Explicit ownership. No dependency-injection framework, no service locator, no
  speculative plugin system.
* Prefer `std::expected<T, Error>` over exceptions for expected failures.
* Header guards are `#pragma once`.
* Qt signal/slot connections use the pointer-to-member syntax, never the string form.

## Tests

* New non-UI logic needs a unit test in `tests/unit/`.
* New libpq behavior needs an integration test in `tests/integration/`.
* Do not assert exact catalog SQL text — assert behavior and query counts, so that
  harmless query improvements do not break the suite.
* Tests must never touch the developer's real state: integration and GUI tests set
  isolated `XDG_CONFIG_HOME` / `XDG_DATA_HOME` and generate unique credentials at runtime.
* Performance budgets are recorded every run; only egregious breaches fail the build.

- Files written for the user (exports) go through `QSaveFile` and are created
  owner-only. A failed write must leave the previous file intact, and a result
  set is usually the most confidential thing on the machine — the default umask
  on most Linux systems would make it world-readable. Both are covered by
  `tst_exportui`, and both were proven by removing them and watching it fail.

- The sidebar's item background is blanked by the stylesheet, so
  `SchemaTreeDelegate` is the *only* thing that paints selection. It must paint
  every row: a row it returns early on gets no selection at all, which is what
  happened to connection rows for several commits. Covered by
  `tst_schematreedelegate`, which counts accent pixels rather than comparing
  screenshots.
- An import is all rows or none. `Connection::importRows` pulls batches from a
  `db::ImportSource` inside one transaction and rolls back on the first bad
  line, so a two-gigabyte file costs one batch of memory and a failure leaves
  the table exactly as it was. Proven by mutating the ROLLBACK to a COMMIT and
  watching `tst_import` fail.

- Dialog buttons carry a `primary` property on the one action the dialog exists
  to perform; everything else gets `setAutoDefault(false)`. Before this, the
  accent outline marked whichever button had focus, so tabbing to Cancel made
  Cancel look like the action.
- A new console follows `selectedConnection()` — sidebar first, then the tab in
  front of *either* kind. Asking only for the current `QueryTab` falls through
  to `m_connections.front()` whenever a browse tab is in front, which opens the
  console on the wrong data source.
- Which schemas a connection lists is a fact about that connection (workspace
  migration 4), not a view setting. An empty list means *all* of them; a picker
  that can empty the sidebar is one that eventually will.

- The stylesheet is filled with `${named}` tokens, never `QString::arg`'s `%1`,
  `%2`, … Chained `arg` calls assign to the lowest-numbered markers *present in
  the text*, so deleting the last use of one number silently shifts every later
  value up by one — that is how the SQL editor came to be painted with the
  colour meant for text on the accent, with a clean build and a green suite.
- A theme test must set the sheet on `qApp`, the way the application does.
  Setting it on a parent widget rendered the editor correctly while the
  application was visibly broken, and the test passed for several commits.

- Never forward a key event to another widget from `keyPressEvent` and return.
  If that widget ignores the key, Qt propagates it back to the parent, which
  forwards it again — an infinite loop that takes the process down with a stack
  overflow. `CommandPalette` moves its own selection instead. Covered by
  `tst_commandpalette::arrowKeysAtTheEndsOfTheListDoNotCrash`.
- pg_dump's password goes in a 0600 `PGPASSFILE`, never in argv and never in
  the environment: argv is world-readable through `ps`. `tst_dumprunner` checks
  both the permissions and that no argument contains the password.

- A `Connection` emits `resultFinished` for its own catalog queries — the
  schema tree's and the completion catalog's — as well as for user statements.
  Anything reading it must filter by execution id; a test that waits for "the
  first result" is asserting that nothing else in the application is busy, and
  it breaks the day something else is. `test::waitForResult(spy, id)` exists
  for this.

- A Qt Test method only runs if it is declared under `private slots:`. Put one
  under `private:` and it compiles, links, and never executes — the suite goes
  green having skipped it silently. Check the reported test count, not the
  colour.
- Raw string literals holding SQL or JSON need a delimiter: `R"JSON(...)JSON"`.
  A plain `R"(...)"` is closed early by the `)"` in something as ordinary as
  `"Filter": "(status = 'open'::text)"`.

- Measure before optimising, and record the number. `ctest -L perf` covers both
  the streaming path and the idle footprint; the reference numbers are in
  docs/07-performance-budgets.md. Writing the idle test is what found a
  `QStringList::contains` inside a loop over every relation in the database.

- `MainWindow` is the window: tabs, commands, dialogs, the workspace. It is not
  where a panel's internals live. The connections panel is `ui::Sidebar`, which
  owns its model, view, toolbar and filter and reports what the user did rather
  than deciding what it means. Add the next panel the same way — MainWindow
  reached two thousand lines by absorbing them.

- An item view draws `PE_IndicatorItemViewItemCheck`, not `PE_IndicatorCheckBox`,
  and `QCheckBox::indicator` does not reach it. Do not add a `::indicator` rule
  for `QTreeView`, `QTableView` or `QListView`: one is enough to hand the whole
  indicator to `QStyleSheetStyle`, which then draws its own mark for any state
  the rules miss — that is where the crossed box came from. `tst_theme` fails
  if such a rule reappears.
- Click-outside-to-close does not work for a modal dialog and the code that
  claimed to do it is gone. Qt discards mouse events for a window blocked by a
  modal before any application event filter sees them, and a test using
  `QTest::mouseClick` passes anyway because it posts straight to the widget.
  Escape closes every dialog; that is the tested route.

- Do not assert catalog *counts* across server versions. PostgreSQL 17 started
  reporting NOT NULL in `pg_constraint`, so a table with three visible
  constraints has three on PG 13 and four on PG 18. Assert which kinds are
  present instead; the suite runs against both.

- History is redacted **on the way in**, never on the way out. A secret that
  reaches `workspace.db` has also reached the WAL and any backup taken since,
  and deleting the row afterwards does not undo that. `tst_workspacestore`
  opens the file with raw SQLite and checks the password is not in it.
- `core::sql::redactSecrets` is deliberately incomplete and `tst_redact` pins a
  case it misses, so the other tests cannot be read as a completeness claim.
  The real answer is that history can be turned off and cleared, and the
  preferences and the dialog both say so.

- Run `tools/check.sh` before pushing. It is every gate CI has, with a real
  exit status, and it names what it skipped rather than passing it. Do not
  hand-roll a pipeline of greps for this: the habit it replaces ended in an
  unconditional `echo ok` and reported a clean build while the `-Werror` job
  had been failing for two commits.

  Do not pipe it either. `./tools/check.sh | tail -20` reports *tail's* exit
  status, which is always zero, so a failing gate reads as a pass unless you
  happen to notice the summary line. Redirect to a file and read the file.

- CI runs clang-tidy 18 (Ubuntu 24.04); this machine has 22. `clang-analyzer-*`
  is enabled by *default* — a `.clang-tidy` `Checks:` list adds to clang-tidy's
  defaults rather than replacing them — and its check set and false positives
  move between releases. "Clean locally" therefore does not imply "clean on
  CI". When a tidy warning only appears on one version, disable the check by
  name with the reason, the way the other entries in `.clang-tidy` are, rather
  than scattering NOLINT.

- Dialogs are shown with `ui::runDialog`, never `QDialog::exec()`. `exec()`
  makes a dialog application-modal, and Qt discards mouse events for a window a
  modal blocks *before* any application event filter sees them — measured: with
  `exec()` a filter sees zero presses on the window behind, with or without
  `grabMouse()`. `runDialog` shows the dialog non-modally, spins its own event
  loop, and **swallows** the outside click so dismissing never also presses
  whatever was under the pointer. `QMessageBox` keeps `exec()`: a confirmation
  is exactly the thing that must not vanish on a stray click.

- Anything a command's `isEnabled` touches must exist before
  `registerCommands()` runs. Enablement is re-evaluated during construction, so
  a member created after that call is null when the first command asks — which
  is a segfault in seven test binaries, not a warning.

- Text from the server is never handed to Qt as-is. Qt's default text format is
  `Qt::AutoText` and tooltips are always rich text, so a table comment or an
  error message containing `<img src="http://elsewhere/x">` makes the client
  fetch it — the same defect as "XSS via a rogue server version string" in
  other clients, minus the browser. Labels get `ui::makePlain`, tooltips get
  `ui::escapeForTooltip`. `tst_servertext` fails if either is dropped.

- Commit messages are Conventional Commits: `type(scope): subject`. Types:
  feat, fix, refactor, perf, test, docs, build, chore. Scopes are the layer or
  area: db, app, ui, core, build, security. Subject only — no body, no
  trailers, under about 72 characters.

- The SSH tunnel shells out to OpenSSH and never negotiates on two options:
  `StrictHostKeyChecking=yes` and `BatchMode=yes`. There is no SSH password
  field anywhere — not in the config, not in the dialog, not in the workspace
  schema — because argv is world-readable through `ps` and the agent already
  solves this. `tst_sshtunnel` fails if a weakening option or the word
  "password" appears in the arguments.

- Extra libpq parameters are **allowlisted**, never blocklisted. A blocklist is
  a list of the redirections somebody thought of: `hostaddr` moves the
  connection while keeping the hostname TLS checks against, `service` loads a
  whole definition from a file, `sslmode` and `sslrootcert` downgrade
  verification, `passfile` points at another `.pgpass`. Only timing and
  labelling keywords are accepted, and a refused one is *named* — silently
  dropping it looks like a setting that had no effect.

- `core::fuzzyMatches` for yes/no, `core::fuzzyMatch` when the order of results
  matters. The scoring version runs a dynamic program; using it to hide rows
  cost 2.4 ms per keystroke on a schema with a few hundred tables. `tst_fuzzy`
  asserts the two never disagree about whether something matched.

- A new connection to anything off this machine defaults to `sslmode=require`.
  libpq's `prefer` tries TLS and then *silently continues without it* when the
  server declines, so a downgrade needs no more than a server that says no.
  Loopback and unix sockets stay on `prefer`, because insisting on TLS there
  breaks a working local setup and teaches people to reach for `disable`. A
  mode the user picked, or one loaded from the workspace, is never overwritten.

- A lost link is announced, never silently reconnected. `PgSession::lost` fires
  after the failed result, `Connection` marks itself closed, and the sidebar
  says offline. Reopening on the user's behalf would give them a *new* session:
  an open transaction would be gone, and the next statement would run outside
  the transaction they believe they are in. Reconnect is one keystroke and it
  is theirs to press.

- Text padded for a monospaced reader is measured with `core::terminalWidth`,
  never `QString::size()`. That counts UTF-16 units: right for ASCII and
  Georgian, one column short for every CJK character, one too many for a
  combining accent and for a symbol outside the BMP. `tst_resultexport`'s
  Pretty width test fails when the exporter pads by `size()`.
