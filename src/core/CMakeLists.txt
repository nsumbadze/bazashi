# SPDX-License-Identifier: GPL-3.0-or-later
#
# Pure logic. No Qt GUI, no libpq, no sqlite -- everything here is unit-testable
# without a database and without a display, and the link line is what keeps it
# that way.

add_library(bazashi_core STATIC
    csv/CsvReader.cpp
    Fuzzy.cpp
    QuerySourceSpan.cpp
    LockWait.cpp
    ScriptLog.cpp
    ScriptNotices.cpp
    StatementBatch.cpp
    sql/Classifier.cpp
    sql/Completion.cpp
    sql/ExplainPlan.cpp
    sql/Formatter.cpp
    sql/PsqlScan.cpp
    sql/Redact.cpp
    sql/ResultTitle.cpp
    sql/RowWindow.cpp
    sql/ScriptCheck.cpp
    sql/ScriptSplitter.cpp
    sql/Splitter.cpp
    sql/TableDdl.cpp
    TextWidth.cpp
    Error.cpp
)

target_include_directories(bazashi_core PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(bazashi_core PUBLIC Qt6::Core)
bazashi_set_warnings(bazashi_core)
