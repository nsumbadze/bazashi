# Development

## Arch / Omarchy setup

```sh
sudo pacman -S --needed base-devel cmake ninja qt6-base qt6-wayland postgresql-libs sqlite \
                        libsecret clang docker docker-compose git
```

Everything else is vendored or part of the toolchain. Qt 6 Widgets, `libpq`, `sqlite3` and
`libsecret` are the only external runtime dependencies, and `libsecret` is optional:
without it, configure with `-DBAZASHI_WITH_LIBSECRET=OFF`.
`qt6-wayland` supplies the native Wayland platform plugin used on Hyprland.

`libsecret` needs a running Secret Service to be useful. On Omarchy, `gnome-keyring-daemon`
usually already owns `org.freedesktop.secrets`. Check with:

```sh
busctl --user list | grep org.freedesktop.secrets
```

If nothing owns it, bazashi still runs — it falls back to prompting for the password each
session and never writes it to disk.

## Build

```sh
cmake --preset dev            # Debug, Ninja, compile_commands.json exported
cmake --build --preset dev
./build/dev/bazashi
```

Presets: `dev` (Debug), `release` (RelWithDebInfo), `ci` (Debug + `-Werror`),
`asan` (Debug + address/UB sanitizers), `legacy-cancel` (forces the pre-17 blocking
cancellation path even on a modern libpq).

`legacy-cancel` exists so the fallback code is testable on a machine that has libpq 18.
Without it that path would only ever run in one CI job, and would rot:

```sh
cmake --preset legacy-cancel && cmake --build --preset legacy-cancel
BAZASHI_TEST_PG_DSN=... ctest --preset legacy-cancel -L integration
```

## Staged installation

For a staged installation without modifying the system:

```sh
cmake --preset release
cmake --build --preset release
cmake --install build/release --prefix "$PWD/build/install"
```

This stages the executable, desktop metadata and icons. It does not build an Arch
package or register a launcher system-wide. Package installation/upgrade validation
remains part of the [release plan](04-roadmap.md).

## Tests

Tests are labelled so you can run the ones that make sense for what you changed.

```sh
ctest --preset dev -L unit          # no database, no display. Always runnable.
ctest --preset dev -L gui           # runs with QT_QPA_PLATFORM=offscreen
ctest --preset dev -L integration   # needs BAZASHI_TEST_PG_DSN
ctest --preset dev -L perf          # records performance budgets
```

### Integration test databases

Two PostgreSQL versions run side by side, because the project declares support for server
13 through 18 and an untested claim is a false claim.

```sh
docker compose -f docker/docker-compose.yml up -d
docker compose -f docker/docker-compose.yml ps      # wait for both to be healthy
```

| Container | Port | DSN |
|---|---|---|
| `bazashi-pg18` | 55432 | `postgresql://bazashi:bazashi@127.0.0.1:55432/bazashi_test` |
| `bazashi-pg13` | 55433 | `postgresql://bazashi:bazashi@127.0.0.1:55433/bazashi_test` |

```sh
export BAZASHI_TEST_PG_DSN="postgresql://bazashi:bazashi@127.0.0.1:55432/bazashi_test"
ctest --preset dev -L integration --output-on-failure
```

Integration tests skip themselves cleanly when `BAZASHI_TEST_PG_DSN` is unset, so
`ctest` without a database still passes.

Tear down with `docker compose -f docker/docker-compose.yml down -v`.

### Tests never touch your real state

Integration and GUI tests set isolated `XDG_CONFIG_HOME` and `XDG_DATA_HOME` into a
temporary directory and generate unique credentials at runtime. Your own connections,
workspace and keyring entries are not read and not modified.

## Formatting and static analysis

```sh
tools/format.sh            # apply clang-format in place
tools/format.sh --check    # verify only — this is what CI runs
tools/tidy.sh              # clang-tidy over compile_commands.json
tools/qt-compat.sh         # reject Qt APIs newer than the supported minimum
```

## Before pushing

```
tools/check.sh
```

One command for every gate CI has, with a real exit status. It runs the
formatter, the Qt-API check, both builds, clang-tidy, and the unit and GUI
suites; with `BAZASHI_TEST_PG_DSN` set it adds the integration and performance
suites and a **headless rehearsal** — the same tests with no fonts and no
session bus, which is the environment CI actually has and where several tests
that quietly assumed a desktop have failed. Set `BAZASHI_TEST_PG13_DSN` as well
to run the integration suite against the oldest supported server.

Anything it cannot run is reported as *skipped*, never as passed. That
distinction is the whole point: the habit this replaces was a shell pipeline
ending in an unconditional `echo ok`, which reported a clean build while the
`-Werror` job had been broken for two commits.


## Supported versions

The project supports more than what happens to be installed on any one machine, and CI
proves it rather than asserting it.

| | Minimum | Also tested |
|---|---|---|
| CMake | 3.28 | |
| Compiler | GCC 13 / Clang 17 | current GCC |
| Qt | 6.4 | current |
| libpq | 14 | 16 (distro), 18 (PGDG) |
| PostgreSQL server | 13 | 18 |

libpq ≥ 17 provides `PQcancelCreate` and chunked-rows mode; on 14–16 the compiled-in
fallbacks (`PQgetCancel`/`PQcancel` on a blocking worker, and `PQsetSingleRowMode`) are
used instead. **Both paths are exercised by CI** — otherwise the fallback would rot
silently on developer machines that all have modern libpq.
