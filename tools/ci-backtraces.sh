#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Read the original CI crash, including failures after Qt Test prints its totals.
# The runner sets core_pattern to this directory followed by /%E.%p.core.
# %E encodes the executable's absolute path with ! in place of /.
set -euo pipefail

core_dir="${1:?usage: ci-backtraces.sh CORE_DIRECTORY}"
shopt -s nullglob
cores=("$core_dir"/*.core)
if [[ ${#cores[@]} -eq 0 ]]; then
    echo "No core dumps found; inspect CTest's LastTest.log for assertion failures."
    exit 0
fi

status=0
for core in "${cores[@]}"; do
    name="${core##*/}"
    name="${name%.core}"
    encoded="${name%.*}"
    executable="${encoded//!//}"
    report="$core.backtrace.txt"
    echo "::group::Crash backtrace: $executable"
    if [[ ! -x "$executable" ]]; then
        echo "Cannot find crashed executable: $executable" > "$report"
        status=1
    elif ! gdb --batch --quiet --nx \
        -ex 'set pagination off' \
        -ex 'set debuginfod enabled off' \
        -ex 'info sharedlibrary' \
        -ex 'thread apply all bt full' \
        "$executable" "$core" > "$report" 2>&1; then
        status=1
    fi
    cat "$report"
    echo '::endgroup::'
done
exit "$status"
