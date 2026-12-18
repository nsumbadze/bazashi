#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build the Debian package for one Ubuntu release, inside that release.
#
#   packaging/deb/build.sh 24.04
#   packaging/deb/build.sh 26.04
#
# The package lands in build/deb-<release>/package/. Build once per release: a
# .deb built on 26.04 depends on 26.04's library versions and will not install
# on 24.04. Needs Docker, not root; files in the tree stay owned by you.
set -euo pipefail

release="${1:?usage: $0 <ubuntu-release, e.g. 24.04>}"
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
image="$(basename "$root" | tr '[:upper:]' '[:lower:]')-deb-build:${release}"
build="build/deb-${release}"

# Ninja's default is one compiler per core plus two, which on a 20-core desktop
# took all its memory and froze it. Half the cores, unless there are so few
# (a CI runner) that nobody is using the rest; a gigabyte per job is about
# twice what one needs. --memory-swap equal to --memory means no swap, so a
# build that hits the limit fails by itself instead of stalling the machine.
cores="$(nproc)"
jobs="${BAZASHI_BUILD_JOBS:-$(( cores > 4 ? cores / 2 : cores ))}"
memory="$(( jobs > 4 ? jobs : 4 ))g"

docker build --quiet --build-arg UBUNTU="$release" -t "$image" \
    -f "$root/packaging/deb/Dockerfile" "$root/packaging/deb" >/dev/null

# Same absolute path inside the container, so the paths CMake caches are
# valid on the host too; the calling user's ids, so nothing becomes root-owned.
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp \
    --cpus "$jobs" --memory "$memory" --memory-swap "$memory" \
    -v "$root:$root" -w "$root" "$image" bash -euc "
        cmake --preset release -B '$build' -DBAZASHI_BUILD_TESTS=OFF
        cmake --build '$build' --parallel '$jobs'
        cpack --config '$build/CPackConfig.cmake' -G DEB -B '$build/package'
    "

ls -1 "$root/$build/package/"*.deb
