# SPDX-License-Identifier: GPL-3.0-or-later
#
# The two files Debian policy requires in /usr/share/doc/<package>/:
#
#   copyright             machine-readable (DEP-5). The project's GPL is cited
#                         by reference to /usr/share/common-licenses/GPL-3, so
#                         no copy of LICENSE is installed beside it.
#   changelog.Debian.gz   one entry for this build, compressed reproducibly.
#
# Included from cmake/Packaging.cmake, which sets BAZASHI_PACKAGE_NAME,
# BAZASHI_PACKAGE_DOCDIR, BAZASHI_DEB_VERSION and BAZASHI_PACKAGE_DISTRO first.
#
# Nothing here is written from memory. Copyright holders and years are read
# from the licence files in the tree; licence texts are copied from them; a
# date comes from SOURCE_DATE_EPOCH or the last commit, never from the clock.

include_guard(GLOBAL)

# ---------------------------------------------------------------------------
# copyright
#
# One stanza per group of bundled files, after the project's own "Files: *".
# DEP-5 lets the last matching stanza win, so osaka-jade's follows the other
# themes'. Each entry: <Files: patterns>|<licence file>|<License: short name>|
# <Comment, or empty>. No ";" in an entry -- CMake reads it as a list separator.
# ---------------------------------------------------------------------------
set(BAZASHI_DEP5_STANZAS
    "src/ui/resources/fonts/*.ttf|src/ui/resources/fonts/OFL.txt|OFL-1.1|The Nerd Fonts v3.5.1 build of JetBrains Mono, compiled into the executable as a Qt resource. Nerd Fonts adds icon glyphs that each carry their own licence, tabled in /usr/share/doc/${BAZASHI_PACKAGE_NAME}/NERD-FONTS-README.md. The glyphs ${BAZASHI_DISPLAY_NAME} draws come from Font Awesome (CC-BY-4.0), Devicons (MIT) and Codicons (CC-BY-4.0). Their copyright holders are not recorded in the source tree."
    "src/ui/resources/themes/*/colors.toml|src/ui/resources/themes/LICENSE|Expat|Omarchy's stock theme colours, compiled into the executable as Qt resources."
    "src/ui/resources/themes/osaka-jade/*|src/ui/resources/themes/osaka-jade/LICENSE|Expat|Omarchy's Osaka Jade theme colours, compiled into the executable as a Qt resource."
)

# Splits a licence file into its leading copyright lines (returned as a DEP-5
# Copyright: value) and the licence text (returned as an indented DEP-5 body).
function(_bazashi_dep5_from_licence path out_copyright out_body)
    file(READ "${path}" _text)
    string(REPLACE "\r" "" _text "${_text}")
    # The header: blank lines, an "MIT License" title and "Copyright ..." lines.
    string(REGEX MATCH "^((MIT License|Copyright[^\n]*|[ \t]*)\n)+" _header "${_text}")
    string(LENGTH "${_header}" _header_length)
    string(SUBSTRING "${_text}" ${_header_length} -1 _body)

    string(REGEX MATCHALL "Copyright[^\n]*" _lines "${_header}")
    set(_holders "")
    foreach(_line IN LISTS _lines)
        string(REGEX REPLACE "^Copyright *(\\([cC]\\)|©)? *" "" _line "${_line}")
        string(STRIP "${_line}" _line)
        if(_holders)
            string(APPEND _holders "\n ${_line}")
        else()
            set(_holders "${_line}")
        endif()
    endforeach()
    if(NOT _holders)
        message(FATAL_ERROR "No copyright line at the top of ${path}; "
                            "debian/copyright cannot name a holder for it.")
    endif()

    string(STRIP "${_body}" _body)
    string(REPLACE "\n" "\n " _body " ${_body}")
    # An empty line inside a field is written " ." in a Debian control file.
    # Twice, because a match consumes the newline the next blank line starts with.
    string(REGEX REPLACE "\n [ \t]*\n" "\n .\n" _body "${_body}")
    string(REGEX REPLACE "\n [ \t]*\n" "\n .\n" _body "${_body}")
    set(${out_copyright} "${_holders}" PARENT_SCOPE)
    set(${out_body} "${_body}" PARENT_SCOPE)
endfunction()

# The project has no copyright line of its own anywhere in the tree, so the
# holder is the name the AppStream metadata already uses, with no year.
set(_bazashi_copyright
"Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: ${BAZASHI_PACKAGE_NAME}
Source: ${PROJECT_HOMEPAGE_URL}

Files: *
Copyright: The ${BAZASHI_DISPLAY_NAME} contributors
License: GPL-3+
 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.
 .
 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.
 .
 On Debian systems, the complete text of the GNU General Public License
 version 3 can be found in /usr/share/common-licenses/GPL-3.
")

foreach(_entry IN LISTS BAZASHI_DEP5_STANZAS)
    string(REPLACE "|" ";" _fields "${_entry}")
    list(LENGTH _fields _n)
    if(NOT _n EQUAL 4)
        message(FATAL_ERROR "BAZASHI_DEP5_STANZAS entry needs 4 '|'-separated "
                            "fields and no ';', got ${_n}: ${_entry}")
    endif()
    list(GET _fields 0 _files)
    list(GET _fields 1 _licence_file)
    list(GET _fields 2 _short)
    list(GET _fields 3 _comment)
    if(NOT EXISTS "${PROJECT_SOURCE_DIR}/${_licence_file}")
        message(WARNING "Licence file missing, left out of debian copyright: ${_licence_file}")
        continue()
    endif()
    _bazashi_dep5_from_licence("${PROJECT_SOURCE_DIR}/${_licence_file}" _holders _body)
    string(APPEND _bazashi_copyright "\nFiles: ${_files}\nCopyright: ${_holders}\n")
    if(_comment)
        string(APPEND _bazashi_copyright "Comment: ${_comment}\n")
    endif()
    string(APPEND _bazashi_copyright "License: ${_short}\n${_body}\n")
endforeach()

file(WRITE "${PROJECT_BINARY_DIR}/generated/debian/copyright" "${_bazashi_copyright}")
install(FILES "${PROJECT_BINARY_DIR}/generated/debian/copyright"
        DESTINATION "${BAZASHI_PACKAGE_DOCDIR}")

# ---------------------------------------------------------------------------
# changelog.Debian.gz
#
# The entry's date is SOURCE_DATE_EPOCH when the caller sets it, and otherwise
# the committer date of HEAD: the same tree always yields the same file.
# ---------------------------------------------------------------------------
set(_bazashi_epoch "")
if(DEFINED ENV{SOURCE_DATE_EPOCH} AND NOT "$ENV{SOURCE_DATE_EPOCH}" STREQUAL "")
    set(_bazashi_epoch "$ENV{SOURCE_DATE_EPOCH}")
else()
    find_package(Git QUIET)
    if(GIT_FOUND)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${PROJECT_SOURCE_DIR}" log -1 --format=%ct
                        OUTPUT_VARIABLE _bazashi_epoch OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET RESULT_VARIABLE _bazashi_git_result)
        if(NOT _bazashi_git_result EQUAL 0)
            set(_bazashi_epoch "")
        endif()
    endif()
endif()

find_program(BAZASHI_GZIP gzip)
if(NOT _bazashi_epoch MATCHES "^[0-9]+$")
    message(WARNING "Neither SOURCE_DATE_EPOCH nor a git commit date is available, "
                    "so no changelog.Debian.gz is installed (lintian: no-changelog). "
                    "Set SOURCE_DATE_EPOCH to build the package outside a git checkout.")
elseif(NOT BAZASHI_GZIP)
    message(WARNING "gzip not found, so no changelog.Debian.gz is installed.")
else()
    # string(TIMESTAMP) formats SOURCE_DATE_EPOCH rather than the clock when it
    # is set; set it for this one call and put the caller's value back.
    set(_bazashi_saved_epoch "$ENV{SOURCE_DATE_EPOCH}")
    set(ENV{SOURCE_DATE_EPOCH} "${_bazashi_epoch}")
    string(TIMESTAMP _bazashi_changelog_date "%a, %d %b %Y %H:%M:%S +0000" UTC)
    set(ENV{SOURCE_DATE_EPOCH} "${_bazashi_saved_epoch}")

    cmake_host_system_information(RESULT _bazashi_codename QUERY DISTRIB_VERSION_CODENAME)
    if(NOT _bazashi_codename)
        set(_bazashi_codename "UNRELEASED")
    endif()

    file(WRITE "${PROJECT_BINARY_DIR}/generated/debian/changelog.Debian"
"${BAZASHI_PACKAGE_NAME} (${BAZASHI_DEB_VERSION}) ${_bazashi_codename}; urgency=medium

  * ${BAZASHI_DISPLAY_NAME} ${PROJECT_VERSION}, built for ${BAZASHI_PACKAGE_DISTRO}.

 -- ${BAZASHI_PACKAGE_MAINTAINER}  ${_bazashi_changelog_date}
")
    # -n: no name and no timestamp in the gzip header, so the bytes depend only
    # on the text.
    execute_process(COMMAND "${BAZASHI_GZIP}" -9n -c
                            "${PROJECT_BINARY_DIR}/generated/debian/changelog.Debian"
                    OUTPUT_FILE "${PROJECT_BINARY_DIR}/generated/debian/changelog.Debian.gz"
                    RESULT_VARIABLE _bazashi_gzip_result)
    if(NOT _bazashi_gzip_result EQUAL 0)
        message(FATAL_ERROR "gzip failed on the Debian changelog")
    endif()
    install(FILES "${PROJECT_BINARY_DIR}/generated/debian/changelog.Debian.gz"
            DESTINATION "${BAZASHI_PACKAGE_DOCDIR}")
endif()
