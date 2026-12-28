# SPDX-License-Identifier: GPL-3.0-or-later
#
# Orchestration and local state. Knows about db; knows nothing about widgets.

add_library(bazashi_app STATIC
    ColumnFacts.cpp
    CommandRegistry.cpp
    Connection.cpp
    CompletionCatalog.cpp
    CsvImportSource.cpp
    DbIoPool.cpp
    DumpRunner.cpp
    LibsecretStore.cpp
    ProcessHardening.cpp
    SafetyPolicy.cpp
    SchemaCatalog.cpp
    BlockerProbe.cpp
    SqlFile.cpp
    ScriptRun.cpp
    Settings.cpp
    SshTunnel.cpp
    Sqlite.cpp
    WorkspaceStore.cpp
    SecretStore.cpp
)

target_include_directories(bazashi_app PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(bazashi_app PUBLIC bazashi_core bazashi_db Qt6::Core Qt6::Network)
target_link_libraries(bazashi_app PRIVATE bazashi_branding SQLite::SQLite3)

if(BAZASHI_WITH_LIBSECRET)
    target_link_libraries(bazashi_app PRIVATE PkgConfig::LIBSECRET)
    target_compile_definitions(bazashi_app PUBLIC BAZASHI_WITH_LIBSECRET=1)
else()
    target_compile_definitions(bazashi_app PUBLIC BAZASHI_WITH_LIBSECRET=0)
endif()
bazashi_set_warnings(bazashi_app)
