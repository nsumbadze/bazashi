# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build environment for the Debian package: one image per Ubuntu release,
# because a .deb records the library versions it was linked against.
#   docker build --build-arg UBUNTU=24.04 -f packaging/deb/Dockerfile packaging/deb
ARG UBUNTU=24.04
FROM ubuntu:${UBUNTU}
ENV DEBIAN_FRONTEND=noninteractive
# dpkg-dev provides dpkg-shlibdeps (Depends: generation); file is how CPack
# finds the ELF objects to hand it; git dates the Debian changelog entry from
# the last commit when SOURCE_DATE_EPOCH is not set.
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config dpkg-dev file git \
      qt6-base-dev libpq-dev libsqlite3-dev libsecret-1-dev \
 && rm -rf /var/lib/apt/lists/*
