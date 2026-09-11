#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Apply clang-format to every source file, or verify formatting with --check.
# CI uses clang-format 18. Set CLANG_FORMAT to the same version when the local
# default differs: newer formatters can disagree even with the same style file.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

mapfile -t files < <(find src tests -type f \( -name '*.cpp' -o -name '*.h' \) | sort)

if [[ ${#files[@]} -eq 0 ]]; then
    echo "no source files found"
    exit 0
fi

clang_format="${CLANG_FORMAT:-clang-format}"
if ! command -v "$clang_format" >/dev/null 2>&1; then
    echo "error: $clang_format not found; set CLANG_FORMAT to override" >&2
    exit 1
fi

"$clang_format" --version

if [[ "${1:-}" == "--check" ]]; then
    "$clang_format" --dry-run --Werror "${files[@]}"
    echo "formatting ok (${#files[@]} files)"
else
    "$clang_format" -i "${files[@]}"
    echo "formatted ${#files[@]} files"
fi
