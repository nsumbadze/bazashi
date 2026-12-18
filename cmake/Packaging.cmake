# SPDX-License-Identifier: GPL-3.0-or-later
#
# Licence files and the Debian package.
#
# The executable's install rule lives in src/CMakeLists.txt, and the desktop
# entry, AppStream metadata and icon are installed by cmake/Branding.cmake.
# This file adds the licences (and, on Debian-family systems, the copyright
# and changelog files from cmake/DebianDocs.cmake) and configures CPack. It must be included after
# both, from the top-level CMakeLists.txt.
#
#   cmake --preset release -B build/deb-24.04 -DBAZASHI_BUILD_TESTS=OFF
#   cmake --build build/deb-24.04
#   cpack --config build/deb-24.04/CPackConfig.cmake -G DEB -B build/deb-24.04/package
#
# packaging/deb/build.sh runs exactly that inside a container of the release
# being targeted. That matters: a .deb carries the library versions of the
# machine it was built on, so one built on 26.04 does not install on 24.04.

include_guard(GLOBAL)
include(GNUInstallDirs)

# Debian package names are lower case; the executable name is the package name.
string(TOLOWER "${BAZASHI_APP_NAME}" BAZASHI_PACKAGE_NAME)
set(BAZASHI_PACKAGE_DOCDIR "${CMAKE_INSTALL_DATADIR}/doc/${BAZASHI_PACKAGE_NAME}")

# The distribution the package is built on goes into the file name and the
# Debian revision. Override for a cross-release build only if you know the
# toolchain and libraries really match the target.
cmake_host_system_information(RESULT _bazashi_distro_id QUERY DISTRIB_ID)
cmake_host_system_information(RESULT _bazashi_distro_version QUERY DISTRIB_VERSION_ID)
if(_bazashi_distro_id AND _bazashi_distro_version)
    set(_bazashi_distro_default "${_bazashi_distro_id}${_bazashi_distro_version}")
else()
    set(_bazashi_distro_default "unknown")
endif()
set(BAZASHI_PACKAGE_DISTRO "${_bazashi_distro_default}" CACHE STRING
    "Distribution tag for the package file name and revision, e.g. ubuntu24.04")

# Upstream version from project(); the revision names the release it was built
# for. "~" sorts before anything, so 0.1.0-1~ubuntu24.04 < 0.1.0-1~ubuntu26.04
# < 0.1.0-1: a distribution upgrade replaces the old build with the new one.
set(BAZASHI_DEB_REVISION "1~${BAZASHI_PACKAGE_DISTRO}")
set(BAZASHI_DEB_VERSION "${PROJECT_VERSION}-${BAZASHI_DEB_REVISION}")

# Debian's architecture name (amd64), not the CPU's (x86_64).
find_program(BAZASHI_DPKG dpkg)
if(BAZASHI_DPKG)
    execute_process(COMMAND "${BAZASHI_DPKG}" --print-architecture
                    OUTPUT_VARIABLE _bazashi_deb_arch OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
if(NOT _bazashi_deb_arch)
    set(_bazashi_deb_arch "${CMAKE_SYSTEM_PROCESSOR}")
endif()
# Debian wants a DEP-5 copyright file and a changelog in the doc directory,
# and the GPL cited from /usr/share/common-licenses rather than copied. That
# directory exists only on Debian-family systems, so elsewhere -- a staged
# install, another distribution's package -- LICENSE is installed instead.
if(BAZASHI_DPKG)
    set(_bazashi_debian_docs_default ON)
else()
    set(_bazashi_debian_docs_default OFF)
endif()
option(BAZASHI_DEBIAN_DOCS
       "Install Debian's copyright and changelog.Debian.gz instead of LICENSE"
       ${_bazashi_debian_docs_default})


# ---------------------------------------------------------------------------
# Licences
#
# The project's own licence, then one entry per third-party work that is
# compiled into the binary (as a Qt resource or otherwise). Every entry that
# is present is installed under share/doc/<package>/ and named in a generated
# THIRD-PARTY file, so the notice and the list cannot disagree.
#
# Each entry is: <licence file, relative to the source tree>|<installed name>|
#                <component>|<licence>|<upstream>
# No ";" anywhere in an entry: CMake reads it as a list separator.
#
# The files are the ones src/ui/resources/ ships next to the resources they
# cover, copied from upstream (provenance in the README.md beside each). An
# entry whose file is missing is skipped and reported at configure time, never
# invented: if the resources move, correct the paths here. Adding a resource
# from somewhere new means adding its licence here in the same change.
# ---------------------------------------------------------------------------
set(BAZASHI_THIRD_PARTY_LICENSES
    "src/ui/resources/fonts/OFL.txt|OFL-1.1-JetBrainsMono-Nerd-Font.txt|JetBrainsMono Nerd Font (Nerd Fonts v3.5.1 build of JetBrains Mono)|OFL-1.1|https://github.com/ryanoasis/nerd-fonts"
    "src/ui/resources/fonts/NERD-FONTS-README.md|NERD-FONTS-README.md|Icon glyphs Nerd Fonts patches into that font|per icon set, tabled in that file - the ones drawn are Font Awesome (CC-BY-4.0), Devicons (MIT) and Codicons (CC-BY-4.0)|https://github.com/ryanoasis/nerd-fonts"
    "src/ui/resources/themes/LICENSE|MIT-Omarchy.txt|Omarchy stock theme colours (themes/*/colors.toml)|MIT|https://github.com/omacom/omarchy"
    "src/ui/resources/themes/osaka-jade/LICENSE|MIT-Omarchy-Osaka-Jade.txt|Osaka Jade theme colours|MIT|https://github.com/omacom/omarchy-osaka-jade-theme"
)

# Where each bundled file came from (upstream commit, release, checksum),
# installed next to the licences: <file>|<installed name>|<what it covers>
set(BAZASHI_THIRD_PARTY_PROVENANCE
    "src/ui/resources/fonts/README.md|PROVENANCE-fonts.md|the bundled fonts"
    "src/ui/resources/themes/README.md|PROVENANCE-themes.md|the bundled theme colours"
)

if(BAZASHI_DEBIAN_DOCS)
    include(DebianDocs)
    set(_bazashi_gpl_where
        "/usr/share/common-licenses/GPL-3, and every licence\nis summarised in the copyright file in this directory")
else()
    install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"
            DESTINATION "${BAZASHI_PACKAGE_DOCDIR}")
    set(_bazashi_gpl_where "LICENSE in this directory")
endif()

set(_bazashi_third_party_text
"Third-party works included in ${BAZASHI_DISPLAY_NAME}\n\n${BAZASHI_DISPLAY_NAME} itself is licensed under GPL-3.0-or-later; the full text is in\n${_bazashi_gpl_where}.\n\nThe works below are compiled into the ${BAZASHI_APP_NAME} executable. Each one's licence\ntext is installed next to this file under the name given.\n")
set(_bazashi_third_party_count 0)
set(_bazashi_have_font_licence OFF)

foreach(_entry IN LISTS BAZASHI_THIRD_PARTY_LICENSES)
    string(REPLACE "|" ";" _fields "${_entry}")
    list(LENGTH _fields _n)
    if(NOT _n EQUAL 5)
        message(FATAL_ERROR "BAZASHI_THIRD_PARTY_LICENSES entry needs 5 '|'-separated "
                            "fields and no ';', got ${_n}: ${_entry}")
    endif()
    list(GET _fields 0 _source)
    list(GET _fields 1 _installed)
    list(GET _fields 2 _component)
    list(GET _fields 3 _licence)
    list(GET _fields 4 _upstream)
    if(EXISTS "${PROJECT_SOURCE_DIR}/${_source}")
        install(FILES "${PROJECT_SOURCE_DIR}/${_source}"
                DESTINATION "${BAZASHI_PACKAGE_DOCDIR}"
                RENAME "${_installed}")
        string(APPEND _bazashi_third_party_text
            "\n${_component}\n  Licence:  ${_licence}\n  Text:     ${_installed}\n  Upstream: ${_upstream}\n")
        math(EXPR _bazashi_third_party_count "${_bazashi_third_party_count} + 1")
        if(_licence STREQUAL "OFL-1.1")
            set(_bazashi_have_font_licence ON)
        endif()
    else()
        message(WARNING "Licence file missing, not packaged: ${_source} (${_component}). "
                        "If that resource is gone, remove its entry from "
                        "BAZASHI_THIRD_PARTY_LICENSES; if it is not, the package "
                        "would ship it without its licence.")
    endif()
endforeach()

if(_bazashi_third_party_count EQUAL 0)
    string(APPEND _bazashi_third_party_text "\nNone at present.\n")
endif()

set(_bazashi_provenance_text "")
foreach(_entry IN LISTS BAZASHI_THIRD_PARTY_PROVENANCE)
    string(REPLACE "|" ";" _fields "${_entry}")
    list(LENGTH _fields _n)
    if(NOT _n EQUAL 3)
        message(FATAL_ERROR "BAZASHI_THIRD_PARTY_PROVENANCE entry needs 3 '|'-separated "
                            "fields and no ';', got ${_n}: ${_entry}")
    endif()
    list(GET _fields 0 _source)
    list(GET _fields 1 _installed)
    list(GET _fields 2 _covers)
    if(EXISTS "${PROJECT_SOURCE_DIR}/${_source}")
        install(FILES "${PROJECT_SOURCE_DIR}/${_source}"
                DESTINATION "${BAZASHI_PACKAGE_DOCDIR}"
                RENAME "${_installed}")
        string(APPEND _bazashi_provenance_text "  ${_installed}  for ${_covers}\n")
    else()
        message(WARNING "Provenance file missing, not packaged: ${_source}")
    endif()
endforeach()
if(_bazashi_provenance_text)
    string(APPEND _bazashi_third_party_text
        "\nWhere each one came from (upstream commit, release, checksum):\n"
        "${_bazashi_provenance_text}")
endif()

# A font embedded without its licence is a redistribution we have no right to
# make. Fail loudly rather than ship it.
file(GLOB_RECURSE _bazashi_embedded_fonts
     "${PROJECT_SOURCE_DIR}/src/*.ttf" "${PROJECT_SOURCE_DIR}/src/*.otf"
     "${PROJECT_SOURCE_DIR}/src/*.woff" "${PROJECT_SOURCE_DIR}/src/*.woff2")
if(_bazashi_embedded_fonts AND NOT _bazashi_have_font_licence)
    list(JOIN _bazashi_embedded_fonts "\n  " _bazashi_font_list)
    message(WARNING
        "Font files are in the source tree but no font licence is registered in "
        "cmake/Packaging.cmake (BAZASHI_THIRD_PARTY_LICENSES):\n  ${_bazashi_font_list}\n"
        "A package built now would redistribute them without their licence.")
endif()

file(WRITE "${PROJECT_BINARY_DIR}/generated/THIRD-PARTY" "${_bazashi_third_party_text}")
install(FILES "${PROJECT_BINARY_DIR}/generated/THIRD-PARTY"
        DESTINATION "${BAZASHI_PACKAGE_DOCDIR}")

# ---------------------------------------------------------------------------
# CPack: Debian package
# ---------------------------------------------------------------------------

set(CPACK_PACKAGE_NAME                 "${BAZASHI_PACKAGE_NAME}")
set(CPACK_PACKAGE_VENDOR               "The ${BAZASHI_DISPLAY_NAME} contributors")
set(CPACK_PACKAGE_VERSION              "${PROJECT_VERSION}")
# Debian synopses do not start with an article (lintian
# description-synopsis-starts-with-article): "A fast, ..." becomes "Fast, ...".
string(REGEX REPLACE "^(A|An|The) +" "" _bazashi_synopsis "${PROJECT_DESCRIPTION}")
string(SUBSTRING "${_bazashi_synopsis}" 0 1 _bazashi_first)
string(SUBSTRING "${_bazashi_synopsis}" 1 -1 _bazashi_rest)
string(TOUPPER "${_bazashi_first}" _bazashi_first)
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY  "${_bazashi_first}${_bazashi_rest}")
# Wrapped by hand: CPack copies each line into the control file as it is, and
# Debian tools expect description lines under 80 columns.
set(CPACK_PACKAGE_DESCRIPTION
"A native desktop database client for developers who work with a database
every day: reading data to understand a bug, writing a query to check an
assumption, glancing at a schema they did not write.

PostgreSQL support is native, through libpq, so queries run asynchronously,
can be cancelled for real, and report accurate errors with their position
in your SQL.")
set(CPACK_PACKAGE_HOMEPAGE_URL         "${PROJECT_HOMEPAGE_URL}")
set(CPACK_RESOURCE_FILE_LICENSE        "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_CONTACT              "${BAZASHI_PACKAGE_MAINTAINER}")
set(CPACK_PACKAGING_INSTALL_PREFIX     "/usr")
set(CPACK_GENERATOR                    "DEB")
# RelWithDebInfo carries full debug info; a package ships stripped binaries.
set(CPACK_STRIP_FILES                  ON)
set(CPACK_PACKAGE_CHECKSUM             SHA256)

set(CPACK_DEBIAN_PACKAGE_NAME          "${BAZASHI_PACKAGE_NAME}")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER    "${BAZASHI_PACKAGE_MAINTAINER}")
set(CPACK_DEBIAN_PACKAGE_SECTION       "database")
set(CPACK_DEBIAN_PACKAGE_PRIORITY      "optional")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE      "${PROJECT_HOMEPAGE_URL}")
# Version and revision: see BAZASHI_DEB_VERSION above.
set(CPACK_DEBIAN_PACKAGE_VERSION       "${PROJECT_VERSION}")
set(CPACK_DEBIAN_PACKAGE_RELEASE       "${BAZASHI_DEB_REVISION}")
set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE  "${_bazashi_deb_arch}")
set(CPACK_DEBIAN_FILE_NAME
    "${BAZASHI_PACKAGE_NAME}_${PROJECT_VERSION}_${BAZASHI_PACKAGE_DISTRO}_${_bazashi_deb_arch}.deb")

# Depends: is computed from the binary by dpkg-shlibdeps, never written by hand.
# The names drift between releases -- on 26.04 it is libqt6core6t64 but
# libqt6widgets6 -- and a hand-written list is wrong for one of them.
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS     ON)
# The one exception, and dpkg-shlibdeps cannot find it: Qt loads its platform
# plugins (xcb, offscreen, ...) at run time, and libqt6gui6 only *recommends*
# the package that holds them. Installed with --no-install-recommends, a Widgets
# application without it dies with "no Qt platform plugin could be initialized".
# The name is the same on 24.04 and 26.04. CPack appends the generated list.
set(CPACK_DEBIAN_PACKAGE_DEPENDS       "qt6-qpa-plugins")

# Optional at runtime, so recommended rather than depended on:
#   qt6-wayland    the Wayland platform plugin; without it Qt falls back to XWayland
#   libsecret-1-0  the Secret Service client. Linked today, so dpkg-shlibdeps
#                  also lists it under Depends:; kept here so the intent
#                  survives a build with BAZASHI_WITH_LIBSECRET=OFF
#   gnome-keyring  a Secret Service provider; without one, passwords are
#                  prompted for every session instead of being remembered
#   fonts-adwaita-sans | fonts-inter
#                  the first two UI families ui::Typography::pickInterface
#                  looks for, in its order: Adwaita Sans is what Omarchy gives
#                  Qt applications. 24.04 has no fonts-adwaita-sans, so apt
#                  takes the alternative there; 26.04 gets Adwaita Sans.
#                  Monospace needs nothing: JetBrainsMono Nerd Font is compiled in.
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS
    "qt6-wayland, libsecret-1-0, gnome-keyring, fonts-adwaita-sans | fonts-inter")
# Tools the application shells out to for individual features.
#   postgresql-client  pg_dump, pg_restore and psql for dump and restore
#   openssh-client     ssh for SSH tunnels
set(CPACK_DEBIAN_PACKAGE_SUGGESTS      "postgresql-client, openssh-client")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)

# Values reach CPackConfig.cmake exactly as written here: no second round of
# escaping for the regular expressions below or the newlines above.
set(CPACK_VERBATIM_VARIABLES ON)
# A source tarball must not sweep up build trees or local agent state.
set(CPACK_SOURCE_IGNORE_FILES "/\\.git/" "/build/" "/\\.claude/" "/\\.cache/")

include(CPack)

message(STATUS "Package: ${CPACK_DEBIAN_FILE_NAME} (${_bazashi_third_party_count} third-party licence(s))")
