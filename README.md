<p align="center">
  <img src="packaging/icons/application.svg" width="96" height="96" alt="">
</p>

<h1 align="center">bazashi</h1>

<p align="center">A fast, keyboard-friendly desktop database client for Linux developers.</p>

<!-- Screenshot: add docs/images/main-window.png (made-up demo data only: no real
     hosts, connection names or rows) and uncomment.
<p align="center">
  <img src="docs/images/main-window.png" alt="bazashi with a schema tree, a SQL editor and a result grid">
</p>
-->

Native C++20 / Qt 6 Widgets. Not Electron, not a browser app, not a terminal UI.
PostgreSQL first, through `libpq` directly.

> **Status: pre-alpha.** PostgreSQL browsing, editing, SQL completion, query plans,
> import/export and SSH tunnels are implemented. Daily-driver hardening and release
> validation come next; see the [roadmap](docs/04-roadmap.md).

## What it is

* Adminer's directness — you open it and the data is right there.
* DataGrip's useful power, without the weight, cost, or clutter.
* Omarchy's polish: automatic theme integration, keyboard-first, fast.
* A real desktop application for daily developer database work.

## Features

| | |
|---|---|
| Run the statement under the cursor, or the selection; several statements run in turn, a result tab each | `Ctrl+Return`, `Ctrl+Alt+Return` for all |
| Cancel the running query on the server | `Esc` |
| Find any command | `Ctrl+Shift+P` |
| Schema-aware completion: tables, columns, aliases | `Ctrl+Space` |
| EXPLAIN, and EXPLAIN ANALYZE with per-node timing | `Ctrl+Shift+X`, `Ctrl+Alt+X` |
| Browse a table with server-side filters, sorting and paging | `Ctrl+B` |
| A table's structure, and its `CREATE` script copied as DDL | `Ctrl+Shift+I` |
| Edit cells; changes are applied together in one transaction | |
| Follow foreign keys from a cell | |
| Result headers show each column's type and whether it is a primary, foreign or unique key | |
| Export to CSV, JSON, SQL or a pretty text table, or every result of a SQL file run at once; import CSV, all rows or none | `Ctrl+Shift+E`, `Ctrl+Alt+E`, `Ctrl+I` |
| Dump and restore through `pg_dump` / `pg_restore` | `Ctrl+Shift+D` |
| Query history, redacted, and possible to turn off | `Ctrl+H` |
| SSH tunnels with host keys always checked | |
| Production connections: red accent, confirmations, read-only by default | |

`F1` lists every shortcut. Each one is also a palette entry.

## Install

There are no published packages yet. Build from source, as described below. An
Arch package is planned; see the [roadmap](docs/04-roadmap.md).

On Ubuntu 24.04 and 26.04 you can build a `.deb` with Docker and nothing else:
`packaging/deb/build.sh 26.04`. See [`packaging/deb/README.md`](packaging/deb/README.md).

bazashi runs on Linux. It is developed on Arch Linux under Hyprland (Wayland) and
follows the Omarchy theme when there is one. Elsewhere it looks the same: every stock
Omarchy theme and Omarchy's monospace font ship with it, and Tokyo Night, Omarchy's
default, is the fallback. Ubuntu is built and tested in CI; other desktops should
work but have not been tested yet.

## What it is not

Not an enterprise DBA suite. Not an AI product. Not a lowest-common-denominator
abstraction over every database that ever existed. See [`docs/05-non-goals.md`](docs/05-non-goals.md).

## Daily work and privacy

Open **Commands** in the header or press `Ctrl+Shift+P` to discover actions.
`Ctrl+Return` runs the current statement or selection; `Esc` cancels the active
tab's query. The interface follows the Omarchy theme and keeps SQL monospace.

Connection passwords can use the system keyring, remain in memory until quit,
or be requested on each connection. Query history and remembered SQL editor
contents have separate privacy controls in Preferences. Turn both off when SQL
must not be saved automatically; redaction cannot recognize every secret.

Results stop at one million rows or 128 MiB of owned chunk storage per execution,
with 256 MiB shared across open results and queued chunks. A stopped result is
explicitly incomplete. These limits do not cap total process memory or libpq's
buffers. Whole-table export releases chunks as it writes and keeps the shared
live-memory limit. See [performance budgets](docs/07-performance-budgets.md).

## Building

Requires CMake ≥ 3.28, GCC ≥ 13 or Clang ≥ 17, Qt ≥ 6.4, libpq ≥ 14, SQLite 3, and
optionally libsecret for keyring storage.

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev -L unit

# Everything CI checks, in one command
tools/check.sh
```

Full setup instructions for Arch/Omarchy: [`docs/06-development.md`](docs/06-development.md).

## Documentation

| | |
|---|---|
| [Product principles](docs/00-product-principles.md) | who this is for and what it optimizes |
| [MVP boundary](docs/01-mvp-boundary.md) | the v0.1 definition of done |
| [Interaction model](docs/02-interaction-model.md) | layout, run/cancel semantics, commands |
| [Architecture](docs/03-architecture.md) | layers, threading, ownership, data flow |
| [Roadmap](docs/04-roadmap.md) | phases after v0.1 |
| [Non-goals](docs/05-non-goals.md) | what will not be built |
| [Development](docs/06-development.md) | setup, tests, tooling |
| [Performance budgets](docs/07-performance-budgets.md) | the numbers we hold ourselves to |
| [Decision records](docs/adr/) | why the architecture is the way it is |

## Contributing

Bug reports and pull requests are welcome. Before opening a pull request, run:

```sh
tools/check.sh    # every gate CI runs, and it names whatever it skipped
```

Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/):
`type(scope): subject`. [AGENTS.md](AGENTS.md) holds the project's rules: layering,
threading and safety. Several of them exist because breaking them causes bugs
nobody can see. Read it before changing anything significant.

## License

Copyright © 2026 The bazashi contributors.

GPL-3.0-or-later. See [LICENSE](LICENSE).

## Security

See [SECURITY.md](SECURITY.md) for the threat model, what is guaranteed, what is
not, and how to report a vulnerability privately.
