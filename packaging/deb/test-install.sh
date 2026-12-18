#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Install a built package into a fresh container of the release it was built
# for, and check what a user would hit first.
#
#   packaging/deb/test-install.sh 24.04 build/deb-24.04/package/<file>.deb
#
# Exits non-zero if any check fails. The container is thrown away afterwards;
# the package is mounted read-only, so nothing is written to the tree.
set -euo pipefail

release="${1:?usage: $0 <ubuntu-release> <file.deb> [--no-install-recommends]}"
deb="$(realpath "${2:?usage: $0 <ubuntu-release> <file.deb> [--no-install-recommends]}")"
apt_extra="${3:-}"

# Nothing here compiles; the limits only keep a misbehaving launch contained.
docker run --rm -i --cpus 2 --memory 4g --memory-swap 4g \
    -e DEBIAN_FRONTEND=noninteractive \
    -e APT_EXTRA="$apt_extra" -e DEB="/pkg/$(basename "$deb")" \
    -v "$(dirname "$deb"):/pkg:ro" "ubuntu:${release}" bash -s <<'IN_CONTAINER'
set -uo pipefail
status=0
fail() { echo "FAIL: $*"; status=1; }

# The Docker images drop /usr/share/doc on install; a user's system does not,
# and the licences are part of what is being tested.
rm -f /etc/dpkg/dpkg.cfg.d/excludes
apt-get update -qq >/dev/null
echo "== apt-get install -y $APT_EXTRA $DEB"
# shellcheck disable=SC2086
apt-get install -y $APT_EXTRA "$DEB" >/tmp/apt.log 2>&1 || { tail -30 /tmp/apt.log; exit 1; }
grep -E "^(The following NEW|Setting up .*bazashi|Recommended packages)" /tmp/apt.log || true
pkg="$(dpkg-deb --field "$DEB" Package)"
echo "== installed files"
dpkg -L "$pkg" | while read -r f; do [ -f "$f" ] && echo "$f"; done

echo "== licences"
for f in copyright changelog.Debian.gz THIRD-PARTY; do
    test -s "/usr/share/doc/$pkg/$f" && echo "/usr/share/doc/$pkg/$f: present" \
        || fail "/usr/share/doc/$pkg/$f missing"
done
cat "/usr/share/doc/$pkg/THIRD-PARTY"

# apt skips a recommended package that does not exist without a word, so a
# name that is wrong for this release would otherwise go unnoticed.
echo "== recommended packages"
# Each comma-separated group may list alternatives ("a | b"): it is met when
# any one of them is installed, and must name at least one that exists.
dpkg-deb --field "$DEB" Recommends | tr ',' '\n' | sed 's/^ *//; s/ *$//' > /tmp/recommends
while read -r group; do
    [ -n "$group" ] || continue
    installed="" available=""
    for alt in $(echo "$group" | tr '|' ' '); do
        if dpkg-query -W -f='${Status}' "$alt" 2>/dev/null | grep -q "ok installed"; then
            installed="$alt"; break
        fi
        if [ -z "$available" ] && [ -n "$(apt-cache policy "$alt" 2>/dev/null | sed -n 's/^ *Candidate: //p' | grep -v '(none)')" ]; then
            available="$alt"
        fi
    done
    if [ -n "$installed" ]; then
        echo "$group: $installed installed"
    elif [ -z "$APT_EXTRA" ]; then
        fail "recommended $group: nothing installed (no such package on this release?)"
    elif [ -n "$available" ]; then
        echo "$group: $available available, not installed (--no-install-recommends)"
    else
        fail "recommended $group: no alternative exists on this release"
    fi
done < /tmp/recommends

bin="$(dpkg -L "$pkg" | grep '^/usr/bin/' | head -1)"
echo "== ldd $bin"
ldd "$bin" | tee /tmp/ldd.txt
grep -q "not found" /tmp/ldd.txt && fail "missing libraries for $bin"

plugin="$(find /usr/lib -path '*/qt6/plugins/platforms/libqxcb.so' | head -1)"
if [ -z "$plugin" ]; then
    fail "the xcb platform plugin is not installed"
else
    ldd "$plugin" | grep "not found" && fail "missing libraries for $plugin"
    echo "xcb platform plugin: $plugin"
fi

# Launch: alive after five seconds means it got past platform-plugin loading
# and the first event loop. timeout's 124 (it was still running and stopped on
# SIGTERM) is the success case; -k sends SIGKILL five seconds later, so a
# process that ignores SIGTERM ends as 137 and a failure instead of a hang.
echo "== launch, offscreen"
mkdir -p /tmp/home && mkdir -m 700 -p /tmp/xdg
HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/xdg QT_QPA_PLATFORM=offscreen timeout -k 5 5 "$bin" >/tmp/run.log 2>&1
rc=$?
cat /tmp/run.log
[ "$rc" -eq 124 ] || fail "exited with $rc instead of staying up and stopping on SIGTERM (offscreen)"

echo "== validators"
apt-get install -y -qq desktop-file-utils appstream xvfb xauth >/dev/null 2>&1 \
    || fail "could not install the validators"
for f in $(dpkg -L "$pkg" | grep '^/usr/share/applications/.*\.desktop$'); do
    desktop-file-validate "$f" && echo "desktop-file-validate $f: ok" || fail "desktop-file-validate $f"
    icon="$(sed -n 's/^Icon=//p' "$f")"
    test -f "/usr/share/icons/hicolor/scalable/apps/$icon.svg" \
        && echo "icon $icon.svg: present" || fail "icon $icon missing"
    exe="$(sed -n 's/^Exec=\([^ ]*\).*/\1/p' "$f")"
    command -v "$exe" >/dev/null && echo "Exec $exe: on PATH" || fail "Exec $exe not on PATH"
done
for f in $(dpkg -L "$pkg" | grep '^/usr/share/metainfo/.*\.xml$'); do
    appstreamcli validate --no-net "$f" && echo "appstreamcli $f: ok" || fail "appstreamcli $f"
done

echo "== launch, X11 (xcb under Xvfb)"
HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/xdg QT_QPA_PLATFORM=xcb \
    timeout -k 5 8 xvfb-run -a "$bin" >/tmp/run.log 2>&1
rc=$?
cat /tmp/run.log
[ "$rc" -eq 124 ] || fail "exited with $rc instead of staying up and stopping on SIGTERM (xcb)"

echo
[ "$status" -eq 0 ] && echo "all install checks passed" || echo "at least one install check failed"
exit "$status"
IN_CONTAINER
