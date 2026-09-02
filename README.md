# bazashi

A fast, keyboard-friendly desktop database client for Linux developers.

Native C++20 / Qt 6 Widgets. Not Electron, not a browser app, not a terminal UI.
PostgreSQL first, through `libpq` directly.

> **Status: pre-alpha.** The v0.1 vertical slice is being built increment by increment.
> See [`docs/01-mvp-boundary.md`](docs/01-mvp-boundary.md) for what is and is not in scope.

## What it is

* Adminer's directness — you open it and the data is right there.
* DataGrip's useful power, without the weight, cost, or clutter.
* Omarchy's polish: automatic theme integration, keyboard-first, fast.
* A real desktop application for daily developer database work.

## What it is not

Not an enterprise DBA suite. Not an AI product. Not a lowest-common-denominator
abstraction over every database that ever existed. See [`docs/05-non-goals.md`](docs/05-non-goals.md).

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

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).

## Security

See [SECURITY.md](SECURITY.md) for the threat model, what is guaranteed, what is
not, and how to report a vulnerability privately.
