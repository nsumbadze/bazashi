# SPDX-License-Identifier: GPL-3.0-or-later
#
# FindLibpq — locate libpq and detect which optional APIs it provides.
#
# Defines the imported target Libpq::Libpq plus:
#   Libpq_VERSION            version string
#   LIBPQ_HAS_ASYNC_CANCEL   PQcancelCreate/Start/Poll available (libpq >= 17)
#   LIBPQ_HAS_CHUNK_MODE     PQsetChunkedRowsMode available      (libpq >= 17)
#
# Detection uses the feature macros libpq itself publishes in libpq-fe.h rather
# than a version comparison: the macros are what the header actually guarantees.

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_LIBPQ QUIET libpq)
endif()

find_path(Libpq_INCLUDE_DIR
    NAMES libpq-fe.h
    HINTS ${PC_LIBPQ_INCLUDEDIR} ${PC_LIBPQ_INCLUDE_DIRS}
    PATH_SUFFIXES postgresql)

find_library(Libpq_LIBRARY
    NAMES pq
    HINTS ${PC_LIBPQ_LIBDIR} ${PC_LIBPQ_LIBRARY_DIRS})

set(Libpq_VERSION "${PC_LIBPQ_VERSION}")

if(Libpq_INCLUDE_DIR AND EXISTS "${Libpq_INCLUDE_DIR}/libpq-fe.h")
    file(READ "${Libpq_INCLUDE_DIR}/libpq-fe.h" _libpq_fe_contents)

    string(FIND "${_libpq_fe_contents}" "LIBPQ_HAS_ASYNC_CANCEL" _has_async_cancel)
    string(FIND "${_libpq_fe_contents}" "LIBPQ_HAS_CHUNK_MODE"   _has_chunk_mode)

    if(_has_async_cancel GREATER -1)
        set(LIBPQ_HAS_ASYNC_CANCEL ON)
    else()
        set(LIBPQ_HAS_ASYNC_CANCEL OFF)
    endif()

    if(_has_chunk_mode GREATER -1)
        set(LIBPQ_HAS_CHUNK_MODE ON)
    else()
        set(LIBPQ_HAS_CHUNK_MODE OFF)
    endif()

    unset(_libpq_fe_contents)
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Libpq
    REQUIRED_VARS Libpq_LIBRARY Libpq_INCLUDE_DIR
    VERSION_VAR Libpq_VERSION)

if(Libpq_FOUND AND NOT TARGET Libpq::Libpq)
    add_library(Libpq::Libpq UNKNOWN IMPORTED)
    set_target_properties(Libpq::Libpq PROPERTIES
        IMPORTED_LOCATION "${Libpq_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${Libpq_INCLUDE_DIR}")

    # Surfaced to C++ as 0/1 so code can branch with `if constexpr` style checks
    # instead of scattering #ifdef LIBPQ_HAS_* through the reactor, and so a
    # test can assert that CMake and the compiler agree about which libpq is in
    # play. A silent disagreement would select the modern path in one
    # translation unit and the fallback in another.
    if(LIBPQ_HAS_ASYNC_CANCEL)
        set(_async_cancel 1)
    else()
        set(_async_cancel 0)
    endif()
    if(LIBPQ_HAS_CHUNK_MODE)
        set(_chunk_mode 1)
    else()
        set(_chunk_mode 0)
    endif()

    set_property(TARGET Libpq::Libpq APPEND PROPERTY INTERFACE_COMPILE_DEFINITIONS
        "BAZASHI_LIBPQ_ASYNC_CANCEL=${_async_cancel}"
        "BAZASHI_LIBPQ_CHUNK_MODE=${_chunk_mode}")
endif()

mark_as_advanced(Libpq_INCLUDE_DIR Libpq_LIBRARY)
