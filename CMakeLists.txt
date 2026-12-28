# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)

project(bazashi
    VERSION 0.1.0
    DESCRIPTION "A fast, keyboard-friendly desktop database client for Linux developers"
    HOMEPAGE_URL "https://github.com/nsumbadze/bazashi"
    LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Every user-visible name is derived here and nowhere else. Renaming the
# product means editing cmake/Branding.cmake and the project() call above.
# ---------------------------------------------------------------------------

# C++20, not 23. Nothing here uses a C++23 feature, and asking for one costs
# real portability: Clang 17 with libstdc++ 14 -- Ubuntu 24.04's pairing, and
# one of our two supported compilers -- fails inside <utility> in C++23 mode on
# code GCC 13 compiles without complaint. Raise this when a feature actually
# needs it, and check both supported compilers when you do.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# We do not use C++20 modules. Leaving the scanner on makes GCC emit
# -fmodules-ts/-fdeps-format flags into compile_commands.json that clang-tidy
# cannot parse, and costs a scan pass per translation unit for nothing.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

option(BAZASHI_WITH_LIBSECRET "Store passwords in the system Secret Service" ON)
option(BAZASHI_BUILD_TESTS    "Build the test suites"                        ON)
option(BAZASHI_WERROR         "Treat compiler warnings as errors"            OFF)
option(BAZASHI_SANITIZE       "Enable address and undefined-behaviour sanitizers" OFF)

# Forces the pre-17 PQgetCancel/PQcancel path even when libpq provides the
# asynchronous API. Without this the fallback would only ever be exercised by
# the one CI job that installs an old libpq, and would rot on every developer
# machine. With it, `cmake --preset legacy-cancel` tests the same code anywhere.
option(BAZASHI_FORCE_LEGACY_CANCEL
       "Use the blocking PQcancel path even when libpq 17+ is available" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(Branding)

# --- Dependencies ----------------------------------------------------------

# Minimum Qt is 6.4 (Ubuntu 24.04 ships 6.4.2). Do not raise this without
# updating docs/06-development.md and the CI matrix.
# Network is not optional: app::SshTunnel uses QTcpServer to pick a free
# loopback port and QTcpSocket to wait for the forward. Finding it only
# inside the test block would break every build with tests turned off.
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network)

# Building against a newer Qt than the declared minimum compiles code that will
# not build for anyone on the minimum. That is not hypothetical: a
# QByteArrayView::left() call -- added after 6.4 -- passed every local check and
# broke all ten CI jobs. Nothing in the toolchain can hide the newer APIs, so
# the next best thing is to say so, loudly, every time it configures.
set(BAZASHI_QT_MINIMUM "6.4")
if(Qt6_VERSION VERSION_GREATER "${BAZASHI_QT_MINIMUM}.99")
    message(WARNING
        "Building against Qt ${Qt6_VERSION}, but the supported minimum is "
        "${BAZASHI_QT_MINIMUM}. Anything added to Qt after ${BAZASHI_QT_MINIMUM} "
        "will compile here and fail in CI. CI is the authority on portability; "
        "check the Qt docs for the version an API was introduced in before "
        "using it.")
endif()
if(BAZASHI_BUILD_TESTS)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Test)
    enable_testing()
endif()

find_package(Libpq REQUIRED)
find_package(SQLite3 REQUIRED)

if(BAZASHI_WITH_LIBSECRET)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBSECRET IMPORTED_TARGET libsecret-1)
    if(NOT LIBSECRET_FOUND)
        # Not a warning: a package built on a machine without the headers would
        # look the same as any other and never remember a password.
        message(FATAL_ERROR
            "libsecret-1 not found, and BAZASHI_WITH_LIBSECRET is ON. Install its "
            "development package, or configure with -DBAZASHI_WITH_LIBSECRET=OFF to "
            "build without a keyring: passwords are then asked for in every session.")
    endif()
endif()

if(BAZASHI_FORCE_LEGACY_CANCEL)
    add_compile_definitions(BAZASHI_FORCE_LEGACY_CANCEL=1)
else()
    add_compile_definitions(BAZASHI_FORCE_LEGACY_CANCEL=0)
endif()

if(BAZASHI_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()
include(Hardening)

if(BAZASHI_FORCE_LEGACY_CANCEL OR NOT LIBPQ_HAS_ASYNC_CANCEL)
    set(_bazashi_cancel_path "blocking PQcancel (pre-17 fallback)")
else()
    set(_bazashi_cancel_path "async PQcancelCreate")
endif()

add_subdirectory(src)

if(BAZASHI_BUILD_TESTS)
    add_subdirectory(tests)
endif()

# --- Install and packaging -------------------------------------------------
# The executable is installed by src/CMakeLists.txt; the desktop entry,
# metainfo and icon by cmake/Branding.cmake. This adds the licences and CPack
# (`cpack -G DEB`); see packaging/deb/build.sh for a per-release build.
include(Packaging)

# --- Summary ---------------------------------------------------------------
message(STATUS "")
message(STATUS "${PROJECT_NAME} ${PROJECT_VERSION}")
message(STATUS "  build type    : ${CMAKE_BUILD_TYPE}")
message(STATUS "  Qt            : ${Qt6_VERSION}")
message(STATUS "  libpq         : ${Libpq_VERSION} (async cancel: ${LIBPQ_HAS_ASYNC_CANCEL}, chunked rows: ${LIBPQ_HAS_CHUNK_MODE})")
message(STATUS "  SQLite        : ${SQLite3_VERSION}")
message(STATUS "  libsecret     : ${BAZASHI_WITH_LIBSECRET}")
message(STATUS "  cancel path   : ${_bazashi_cancel_path}")
message(STATUS "  tests         : ${BAZASHI_BUILD_TESTS}")
message(STATUS "  warnings fatal: ${BAZASHI_WERROR}")
message(STATUS "")
