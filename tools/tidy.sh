#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Run clang-tidy over the compilation database.
#
# The database is filtered first. When the project is built with GCC, the
# compile lines contain GCC-only flags (Qt's -mno-direct-extern-access, and
# anything CMake adds for its own bookkeeping) that clang cannot parse; without
# stripping them every file fails with "unknown argument" before a single check
# runs. Filtering is done on a copy -- the real database is left alone so
# editors and language servers keep seeing the true compile lines.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

build_dir="${BAZASHI_BUILD_DIR:-build/dev}"
if [[ ! -f "$build_dir/compile_commands.json" ]]; then
    echo "error: $build_dir/compile_commands.json not found." >&2
    echo "       run: cmake --preset dev" >&2
    exit 1
fi

tidy="${CLANG_TIDY:-clang-tidy}"
if ! command -v "$tidy" >/dev/null 2>&1; then
    echo "error: $tidy not found; set CLANG_TIDY to override" >&2
    exit 1
fi

filtered_dir="$(mktemp -d)"
trap 'rm -rf "$filtered_dir"' EXIT

python3 - "$build_dir/compile_commands.json" "$filtered_dir/compile_commands.json" <<'PY'
import json, re, shlex, sys

# Flags GCC accepts and clang does not. Extend this list rather than adding
# NOLINT comments when a new one appears.
DROP_EXACT = {"-fmodules-ts", "-mno-direct-extern-access", "-fno-keep-inline-dllexport"}
DROP_PREFIX = ("-fdeps-", "-fmodule-mapper=", "-fmodule-only", "-flto=")

src, dst = sys.argv[1], sys.argv[2]
entries = json.load(open(src))
for entry in entries:
    if "command" in entry:
        args = shlex.split(entry["command"])
        args = [a for a in args
                if a not in DROP_EXACT and not a.startswith(DROP_PREFIX)]
        entry["command"] = shlex.join(args)
    elif "arguments" in entry:
        entry["arguments"] = [a for a in entry["arguments"]
                              if a not in DROP_EXACT and not a.startswith(DROP_PREFIX)]
json.dump(entries, open(dst, "w"), indent=1)
PY

# Generated moc sources are not ours to lint.
mapfile -t files < <(find src -type f -name '*.cpp' | sort)
total=${#files[@]}

# One shard of the file list, for splitting the run across CI jobs.
#
# `BAZASHI_TIDY_SHARD=2/4` takes every fourth file starting at the second. The
# files are sorted, so the split is the same on every machine, and every file
# lands in exactly one shard -- a sharding scheme that can drop a file is a
# gate that reports clean because it looked at nothing.
#
# Round-robin rather than contiguous blocks: the slow files are the big Qt ones
# and they sit together alphabetically, so contiguous blocks would give one
# shard most of the work.
shard="${BAZASHI_TIDY_SHARD:-1/1}"
if [[ ! "$shard" =~ ^([0-9]+)/([0-9]+)$ ]]; then
    echo "error: BAZASHI_TIDY_SHARD must look like 2/4, got '$shard'" >&2
    exit 1
fi
shard_index="${BASH_REMATCH[1]}"
shard_count="${BASH_REMATCH[2]}"
if (( shard_index < 1 || shard_count < 1 || shard_index > shard_count )); then
    echo "error: shard $shard is not a shard of anything" >&2
    exit 1
fi

if (( shard_count > 1 )); then
    mapfile -t files < <(
        for i in "${!files[@]}"; do
            if (( i % shard_count == shard_index - 1 )); then
                printf '%s\n' "${files[$i]}"
            fi
        done
    )
    if [[ ${#files[@]} -eq 0 ]]; then
        echo "error: shard $shard of $total files is empty" >&2
        exit 1
    fi
fi

echo "clang-tidy over ${#files[@]} of $total files (shard $shard, build: $build_dir, ${BAZASHI_TIDY_JOBS:-$(nproc)} jobs)"

# clang-tidy exits 0 for any check not listed in WarningsAsErrors, so its exit
# code alone would report success while printing warnings. Count them.
#
# Run in parallel. One clang-tidy process per file, serially, re-parses every Qt
# header fifty times over and took nine minutes on a CI runner; the work is
# embarrassingly parallel and nothing shared is written.
jobs="${BAZASHI_TIDY_JOBS:-$(nproc)}"
output_file="$filtered_dir/output.txt"

set +e
printf '%s\n' "${files[@]}" \
    | xargs -P "$jobs" -I{} "$tidy" -p "$filtered_dir" --quiet {} 2>&1 \
    | tee "$output_file"
tidy_status=${PIPESTATUS[1]}
set -e

warnings=$(grep -cE '^[^ ].*: (warning|error): ' "$output_file" || true)

if [[ "$tidy_status" -ne 0 ]]; then
    echo "clang-tidy FAILED (a WarningsAsErrors check fired)" >&2
    exit "$tidy_status"
fi

if [[ "$warnings" -gt 0 ]]; then
    echo "clang-tidy: $warnings warning(s)" >&2
    exit 1
fi

echo "clang-tidy clean (${#files[@]} files, 0 warnings)"
