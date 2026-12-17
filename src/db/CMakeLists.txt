# SPDX-License-Identifier: GPL-3.0-or-later
#
# Database access. Links libpq; never links bazashi_ui.

add_library(bazashi_db STATIC
    api/Capabilities.cpp
    api/ColumnKind.cpp
    api/ConnectionConfig.cpp
    api/ResultChunk.cpp
    api/ResultMemory.cpp
    api/ResultExport.cpp
    api/RowEdit.cpp
    api/RowImport.cpp
    api/ScriptRun.cpp
    api/TableQuery.cpp
    api/TransactionState.cpp
    pg/PgBlockingWorker.cpp
    pg/PgConnectDiagnosis.cpp
    pg/PgError.cpp
    pg/PgIdentifier.cpp
    pg/PgIntrospect.cpp
    pg/PgSession.cpp
    pg/PgSessionScript.cpp
    pg/PgSessionCopy.cpp
    pg/PgRowEdit.cpp
    pg/PgRowImport.cpp
    pg/PgRows.cpp
    pg/PgTableQuery.cpp
)

target_include_directories(bazashi_db PUBLIC "${CMAKE_SOURCE_DIR}/src")
# libpq is PUBLIC because PgSession.h owns a PGconn through PgRaii.h, so anything
# that holds a session needs the header. That makes the include path reachable
# from bazashi_ui transitively, which linkage alone cannot prevent -- so the
# "ui never touches libpq" rule is enforced by tst_layering, which scans the
# sources, rather than being left to good intentions.
target_link_libraries(bazashi_db
    PUBLIC bazashi_core Qt6::Core Qt6::Network Libpq::Libpq)

bazashi_set_warnings(bazashi_db)
