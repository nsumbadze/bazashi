# SPDX-License-Identifier: GPL-3.0-or-later
#
# Database access. Links libpq; never links bazashi_ui.

add_library(bazashi_db STATIC
    api/Capabilities.cpp
    api/ConnectionConfig.cpp
)

target_include_directories(bazashi_db PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(bazashi_db
    PUBLIC  bazashi_core Qt6::Core
    PRIVATE Libpq::Libpq)

# Capabilities::forCompiledLibpq needs the BAZASHI_LIBPQ_* definitions, and so
# does anything that branches on them. They come from the imported target, which
# is private -- so re-export just the definitions, not the include path or the
# library itself. bazashi_ui must never be able to include libpq-fe.h.
get_target_property(_libpq_defs Libpq::Libpq INTERFACE_COMPILE_DEFINITIONS)
target_compile_definitions(bazashi_db PUBLIC ${_libpq_defs})

bazashi_set_warnings(bazashi_db)
