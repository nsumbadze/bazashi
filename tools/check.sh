#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Everything CI will run, run here first.
#
# The point is the exit status. Every gate below was, at some stage, being
# checked by hand with a pipeline that ended in an unconditional `echo ok` --
# which reported a clean build while the -Werror job had been failing for two
# commits. This returns non-zero if anything fails and says which.
#
# Gates that need something absent -- Docker for the integration suite, a
# second server for the PostgreSQL 13 run -- are skipped and named as skipped,
# never silently passed.
set -uo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

status=0
log="$(mktemp)"
trap 'rm -f "$log"' EXIT

step() {
    local name="$1"
    shift
    printf '%-26s' "$name"
    if "$@" >"$log" 2>&1; then
        echo "ok"
    else
        echo "FAILED"
        sed 's/^/    /' "$log" | tail -30
        status=1
    fi
}

skip() { printf '%-26s%s\n' "$1" "skipped — $2"; }

# Configure first: a build tree that was removed or never created must be a
# reported failure, not an unexplained one three gates later.
step "configure dev"  cmake --preset dev
step "configure ci"   cmake --preset ci

step "format"        ./tools/format.sh --check
step "qt-compat"     ./tools/qt-compat.sh
step "dev build"     cmake --build --preset dev
step "clang-tidy"    ./tools/tidy.sh
step "ci build"      cmake --build --preset ci

# The two suites that need nothing but a display-less environment.
step "unit tests"    ctest --preset dev -L unit
step "gui tests"     env QT_QPA_PLATFORM=offscreen ctest --preset dev -L gui

if [[ -n "${BAZASHI_TEST_PG_DSN:-}" ]]; then
    step "integration tests" ctest --preset dev -L integration
    step "perf budgets"      ctest --preset dev -L perf
else
    skip "integration tests" "BAZASHI_TEST_PG_DSN is not set"
    skip "perf budgets" "BAZASHI_TEST_PG_DSN is not set"
fi

# The environment CI actually has: no fonts, no session bus. Several tests have
# assumed a desktop and only failed once they reached CI.
if [[ -n "${BAZASHI_TEST_PG_DSN:-}" ]]; then
    step "headless rehearsal" env FC_CONFIG_FILE=/dev/null \
        DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent ctest --preset ci
else
    skip "headless rehearsal" "BAZASHI_TEST_PG_DSN is not set"
fi

if [[ -n "${BAZASHI_TEST_PG13_DSN:-}" ]]; then
    step "PostgreSQL 13" env BAZASHI_TEST_PG_DSN="$BAZASHI_TEST_PG13_DSN" \
        ctest --preset dev -L integration
else
    skip "PostgreSQL 13" "BAZASHI_TEST_PG13_DSN is not set"
fi

echo
if [[ "$status" -eq 0 ]]; then
    echo "all gates passed"
else
    echo "at least one gate failed"
fi
exit "$status"
