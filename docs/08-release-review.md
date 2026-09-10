# Daily-driver review — 2026-09-10

## Objective and assessment

bazashi is a PostgreSQL client for daily developer work on Linux, with low idle
overhead, useful editing/query tools, predictable credential handling and an
interface that belongs beside Omarchy's terminal and editor. Keep that focus before
adding engines or expanding into a DBA suite.

The architecture supports that objective: native Qt Widgets, a virtualized grid,
immutable result chunks, up to two shared I/O threads by default and separate
query/metadata sessions.
The product already has substantially more than its original MVP: browsing, queued
row edits, completion, query plans, history, import/export and SSH tunnels. The main
release risk is proving daily-use behavior and installation across supported systems.

The design direction is coherent: compact chrome, installed monospace fonts for SQL
and data, proportional labels, live theme colors and palette-based command discovery.
The review fixed two breaks in that design: application styling could override the
SQL font, and the Commands hint could not be clicked. Native inspection also found
that current Omarchy uses a state-directory theme path that bazashi did not read.

## Changes made

| Area | Result |
|---|---|
| Export privacy | Restrict temporary files before writing; refuse permission failures and incomplete results without replacing existing output |
| SQL privacy | Independent editor-persistence control; stopping tab restoration or history alone is no longer presented as sufficient |
| Memory | Per-execution row/storage limits plus a shared budget that includes queued chunks; explicit partial results |
| Cancellation | Wait for cancel dispatch and main-channel drain before reuse; isolate legacy worker completion ids across sessions |
| Typography and discovery | Preserve SQL monospace under the real application stylesheet; expose Commands through a registry-backed button |
| Omarchy integration | Prefer current state-directory themes and retain support for older config-directory themes; isolate state directories in tests |
| Project plan | Replace stale menu-bar/current-MVP claims and put compatibility, native desktop acceptance and packaging before feature expansion |

## Verification evidence

Evidence is stored locally under ignored `build/review/`; it contains no production
workspace or database credentials. Database checks use generated test credentials
and an isolated PostgreSQL 18.6 fixture.

* `tools/check.sh` completed with exit status 0: dev/CI builds, formatting,
  Qt compatibility, clang-tidy, unit/GUI/integration/performance suites and the
  headless rehearsal passed. PostgreSQL 13 was explicitly skipped because no
  PostgreSQL 13 fixture was available. The final gate log is
  `build/review/check-complete.log`.
* Desktop-session keyring checks passed with no skips: nine Secret Service test
  cases and three credential-path test cases, including lifecycle cases. The
  intentionally bus-free headless rehearsal skips the real-keyring cases;
  `build/review/keyring-check.log` records their separate successful run.
* Export mutation tests fail when pre-write permission protection is removed:
  four cases cover loaded/streaming exports and permission failures.
* Editor-persistence mutation tests fail when the preference is ignored: four
  combinations inspect raw SQLite storage for SQL that must not have been saved.
* Result-memory tests cover ownership across consumers/threads, shared limits,
  partial results, wide rows, transaction state and reuse after cancellation.
* Repeated integration runs exercise modern and forced-legacy cancellation.
  Run these suites sequentially against one fixture: the connection-loss test
  deliberately terminates other test-database sessions.
* Theme tests apply the sheet to `qApp`, check actual font metrics, and replace
  theme symlinks at both state and legacy config paths.
* Offscreen images were inspected at 100% and 125%. Native Hyprland screenshots
  show the tiled app, command palette and Preferences at 125%, with keyboard
  opening and Escape dismissal. The native app uses an isolated workspace and
  a copy of the installed theme.
* Measured performance is recorded in [performance budgets](07-performance-budgets.md).
* The CI build was installed into an isolated staging prefix; the executable,
  desktop entry, AppStream metadata and scalable icon were present. This checks
  CMake's installation output, not package-manager installation or upgrade behavior.

## Remaining release work

PostgreSQL 13, minimum Qt/compiler versions, clean Arch installation/upgrade/removal,
floating windows, mixed-monitor scaling and the rest of the desktop acceptance
matrix were not validated in this review. These remain explicit release gates in
the [roadmap](04-roadmap.md).

The result limits do not bound libpq buffers or total process RSS. SQL redaction is
incomplete; history and remembered editor contents must both be disabled when SQL
must not be saved automatically. Clearing entries does not erase old journals or
backups. TLS `require` encrypts but does not authenticate the server; use
`verify-full` with an appropriate CA. These limits should stay visible in the
product and documentation, rather than becoming a broad claim that the client is
fully secure or ready for every production workflow.
