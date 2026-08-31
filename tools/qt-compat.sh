#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Reject Qt APIs newer than the version this project supports.
#
# Developers here build against a much newer Qt than the declared minimum, so
# an API added in 6.5 or 6.8 compiles locally and fails for everyone else. CI
# catches it, but a full CI build takes four minutes per attempt and the
# failure arrives one API at a time.
#
# This is a blocklist, not a compiler. It cannot know about an API nobody has
# tripped over yet. Add to it every time CI finds one -- the entry costs a line
# and saves the next person the round trip.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

minimum="6.4"
status=0

# pattern <TAB> version <TAB> what to use instead
banned=$(
    cat <<'ENTRIES'
QTest::failOnWarning()	6.8	failOnWarning(QRegularExpression(...)) -- the pattern overload exists in 6.4
\.left(	6.5	on QByteArrayView/QStringView: construct the view, or use first()
\.chopped(	6.5	on QByteArrayView: construct the view directly
ENTRIES
)

while IFS=$'\t' read -r pattern version replacement; do
    [[ -z "$pattern" ]] && continue

    # QByteArrayView is the type that matters for the slicing entries; a
    # QString::left() call is perfectly fine and must not be flagged.
    case "$pattern" in
        '\.left('|'\.chopped(')
            hits=$(grep -rn --include='*.cpp' --include='*.h' -E "ArrayView[a-zA-Z_ ]*\)?${pattern}|View [a-z]+ = [a-z]+${pattern}" src tests 2>/dev/null || true)
            ;;
        *)
            hits=$(grep -rnF "$pattern" --include='*.cpp' --include='*.h' src tests 2>/dev/null || true)
            ;;
    esac

    if [[ -n "$hits" ]]; then
        echo "error: '$pattern' was introduced in Qt $version; this project supports $minimum" >&2
        echo "       use instead: $replacement" >&2
        echo "$hits" | sed 's/^/       /' >&2
        status=1
    fi
done <<<"$banned"

if [[ "$status" -eq 0 ]]; then
    echo "qt-compat ok (no APIs newer than Qt $minimum)"
fi
exit "$status"
