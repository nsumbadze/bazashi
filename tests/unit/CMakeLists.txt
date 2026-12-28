# SPDX-License-Identifier: GPL-3.0-or-later

bazashi_add_test(NAME tst_error LABEL unit
    SOURCES tst_error.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_connectfailure LABEL unit
    SOURCES tst_connectfailure.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_connectionconfig LABEL unit
    SOURCES tst_connectionconfig.cpp
    LIBS bazashi_db bazashi_core)

# "unit" although it opens sockets: the server is in the test process, so it
# needs no database and cannot be missing.
bazashi_add_test(NAME tst_pgsession LABEL unit
    SOURCES tst_pgsession.cpp ../support/FakePgServer.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_layering LABEL unit
    SOURCES tst_layering.cpp
    LIBS bazashi_core)
target_compile_definitions(tst_connectionconfig PRIVATE
    "BAZASHI_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")
target_compile_definitions(tst_layering PRIVATE "BAZASHI_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")

bazashi_add_test(NAME tst_hardening LABEL unit
    SOURCES tst_hardening.cpp
    LIBS bazashi_core)

# A build that was asked for a keyring and cannot have one has to stop, not go
# on without. Configured where pkg-config finds nothing.
add_test(NAME configure_needs_libsecret
    COMMAND ${CMAKE_COMMAND} -S ${CMAKE_SOURCE_DIR}
            -B ${CMAKE_CURRENT_BINARY_DIR}/without-libsecret --fresh -G ${CMAKE_GENERATOR}
            -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} -DCMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH}
            -DBAZASHI_WITH_LIBSECRET=ON -DBAZASHI_BUILD_TESTS=OFF)
set_tests_properties(configure_needs_libsecret PROPERTIES
    LABELS unit
    TIMEOUT 120
    ENVIRONMENT "PKG_CONFIG_LIBDIR=/nonexistent;PKG_CONFIG_PATH="
    PASS_REGULAR_EXPRESSION "libsecret-1 not found, and BAZASHI_WITH_LIBSECRET is ON")

bazashi_add_test(NAME tst_workflow LABEL unit
    SOURCES tst_workflow.cpp
    LIBS bazashi_core)
target_compile_definitions(tst_workflow PRIVATE "BAZASHI_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")

bazashi_add_test(NAME tst_querysourcespan LABEL unit
    SOURCES tst_querysourcespan.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_resultchunk LABEL unit
    SOURCES tst_resultchunk.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_resultmemory LABEL unit
    SOURCES tst_resultmemory.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_splitter LABEL unit
    SOURCES tst_splitter.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_statementbatch LABEL unit
    SOURCES tst_statementbatch.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_rowwindow LABEL unit
    SOURCES tst_rowwindow.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_resulttitle LABEL unit
    SOURCES tst_resulttitle.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_scriptsplitter LABEL unit
    SOURCES tst_scriptsplitter.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_psqlscan LABEL unit
    SOURCES tst_psqlscan.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_scriptlog LABEL unit
    SOURCES tst_scriptlog.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_lockwait LABEL unit
    SOURCES tst_lockwait.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_scriptnotices LABEL unit
    SOURCES tst_scriptnotices.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_pgidentifier LABEL unit
    SOURCES tst_pgidentifier.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_workspacestore LABEL unit
    SOURCES tst_workspacestore.cpp
    LIBS bazashi_app bazashi_db bazashi_core SQLite::SQLite3)

bazashi_add_test(NAME tst_sqlfile LABEL unit
    SOURCES tst_sqlfile.cpp
    LIBS bazashi_app bazashi_core)

bazashi_add_test(NAME tst_fuzzy LABEL unit
    SOURCES tst_fuzzy.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_textwidth LABEL unit
    SOURCES tst_textwidth.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_commandregistry LABEL unit
    SOURCES tst_commandregistry.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_classifier LABEL unit
    SOURCES tst_classifier.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_safetypolicy LABEL unit
    SOURCES tst_safetypolicy.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_tablequery LABEL unit
    SOURCES tst_tablequery.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_columnkind LABEL unit
    SOURCES tst_columnkind.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_settings LABEL unit
    SOURCES tst_settings.cpp
    LIBS bazashi_app bazashi_db bazashi_core SQLite::SQLite3)

bazashi_add_test(NAME tst_rowedit LABEL unit
    SOURCES tst_rowedit.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_resultexport LABEL unit
    SOURCES tst_resultexport.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_csvreader LABEL unit
    SOURCES tst_csvreader.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_rowimport LABEL unit
    SOURCES tst_rowimport.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_dumprunner LABEL unit
    SOURCES tst_dumprunner.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_completion LABEL unit
    SOURCES tst_completion.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_explainplan LABEL unit
    SOURCES tst_explainplan.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_formatter LABEL unit
    SOURCES tst_formatter.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_redact LABEL unit
    SOURCES tst_redact.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_sshtunnel LABEL unit
    SOURCES tst_sshtunnel.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_scriptcheck LABEL unit
    SOURCES tst_scriptcheck.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_scriptrun LABEL unit
    SOURCES tst_scriptrun.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_tableddl LABEL unit
    SOURCES tst_tableddl.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_columnfacts LABEL unit
    SOURCES tst_columnfacts.cpp
    LIBS bazashi_app bazashi_db bazashi_core)
