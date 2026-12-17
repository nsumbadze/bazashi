# SPDX-License-Identifier: GPL-3.0-or-later
#
# The single point of rename.
#
# Every user-visible product string is derived here and reaches the rest of the
# project through generated files: branding.h for code, and the .in templates
# for packaging. No source file and no packaging file contains a literal product
# name. Renaming means editing this file and the project() call.

set(BAZASHI_APP_NAME          "${PROJECT_NAME}"        CACHE STRING "Executable and target name")
set(BAZASHI_DISPLAY_NAME      "Bazashi"                CACHE STRING "Name shown to users")
set(BAZASHI_ORGANIZATION      "bazashi"                CACHE STRING "QCoreApplication organization")
# The identifiers live under io.github.nsumbadze because the project owns no
# domain: GitHub grants each account its github.io name, and Flathub accepts
# ids derived from it. Changing BAZASHI_SECRET_SCHEMA strands passwords saved
# under the old one; changing BAZASHI_APP_ID renames the desktop file.
set(BAZASHI_ORG_DOMAIN        "nsumbadze.github.io"                CACHE STRING "Organization domain")
set(BAZASHI_APP_ID            "io.github.nsumbadze.Bazashi"        CACHE STRING "Desktop/AppStream application id")
set(BAZASHI_SECRET_SCHEMA     "io.github.nsumbadze.Bazashi.Connection" CACHE STRING "libsecret schema name")
# The Maintainer: field of the Debian package. The project publishes no
# contact address, so the default points at the issue tracker; a release
# built for a repository should pass a real "Name <address>" here.
set(BAZASHI_PACKAGE_MAINTAINER
    "The ${BAZASHI_DISPLAY_NAME} contributors <${PROJECT_HOMEPAGE_URL}/issues>"
    CACHE STRING "Debian Maintainer: field, \"Name <address>\"")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/branding.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/bazashi/branding.h"
    @ONLY)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/application.desktop.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/${BAZASHI_APP_ID}.desktop"
    @ONLY)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/application.metainfo.xml.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/${BAZASHI_APP_ID}.metainfo.xml"
    @ONLY)

add_library(bazashi_branding INTERFACE)
target_include_directories(bazashi_branding INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/generated")

include(GNUInstallDirs)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/${BAZASHI_APP_ID}.desktop"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/${BAZASHI_APP_ID}.metainfo.xml"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/metainfo")

# The icon is installed under the application id because that is the name the
# .desktop file's Icon= key resolves against. A scalable SVG only: every size a
# launcher asks for is rendered from it, and a set of hand-exported PNGs would
# be four more files to keep in sync with one drawing.
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icons/application.svg"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
        RENAME "${BAZASHI_APP_ID}.svg")
