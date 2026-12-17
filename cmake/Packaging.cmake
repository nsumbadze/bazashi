# SPDX-License-Identifier: GPL-3.0-or-later
#
# Licence files.
#
# The executable's install rule lives in src/CMakeLists.txt, and the desktop
# entry, AppStream metadata and icon are installed by cmake/Branding.cmake.
# This file adds the licences of the project and of everything compiled into
# it. It must be included after both, from the top-level CMakeLists.txt.

include_guard(GLOBAL)
include(GNUInstallDirs)

# The executable name is the package name, lower case as Debian requires.
string(TOLOWER "${BAZASHI_APP_NAME}" BAZASHI_PACKAGE_NAME)
set(BAZASHI_PACKAGE_DOCDIR "${CMAKE_INSTALL_DATADIR}/doc/${BAZASHI_PACKAGE_NAME}")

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

install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"
        DESTINATION "${BAZASHI_PACKAGE_DOCDIR}")

set(_bazashi_third_party_text
"Third-party works included in ${BAZASHI_DISPLAY_NAME}\n\n${BAZASHI_DISPLAY_NAME} itself is licensed under GPL-3.0-or-later; the full text is in\nLICENSE in this directory.\n\nThe works below are compiled into the ${BAZASHI_APP_NAME} executable. Each one's licence\ntext is installed next to this file under the name given.\n")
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
