# SPDX-License-Identifier: GPL-3.0-or-later
#
# Orchestration and local state. Knows about db; knows nothing about widgets.

add_library(bazashi_app STATIC
    Connection.cpp
    DbIoPool.cpp
    SchemaCatalog.cpp
)

target_include_directories(bazashi_app PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(bazashi_app PUBLIC bazashi_core bazashi_db Qt6::Core)
bazashi_set_warnings(bazashi_app)
