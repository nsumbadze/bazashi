# SPDX-License-Identifier: GPL-3.0-or-later

# Proves the harness itself before any bazashi database code exists: Docker ->
# BAZASHI_TEST_PG_DSN -> ctest label -> libpq linkage -> a reachable server.
# If this fails, nothing downstream is worth debugging.
bazashi_add_test(NAME tst_harness LABEL integration
    SOURCES tst_harness.cpp
    LIBS Libpq::Libpq)

bazashi_add_test(NAME tst_pgconnect LABEL integration
    SOURCES tst_pgconnect.cpp PgSessionHarness.cpp PgTestFixture.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_pgexecute LABEL integration
    SOURCES tst_pgexecute.cpp PgSessionHarness.cpp PgTestFixture.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_resultlimits LABEL integration
    SOURCES tst_resultlimits.cpp PgTestFixture.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_pgcancel LABEL integration
    SOURCES tst_pgcancel.cpp PgSessionHarness.cpp PgTestFixture.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_connection LABEL integration
    SOURCES tst_connection.cpp PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_transaction LABEL integration
    SOURCES tst_transaction.cpp PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_rowapply LABEL integration
    SOURCES tst_rowapply.cpp PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_import LABEL integration
    SOURCES tst_import.cpp PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_lockwait_integration LABEL integration
    SOURCES tst_lockwait.cpp PgSessionHarness.cpp PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_scriptpipeline LABEL integration
    SOURCES tst_scriptpipeline.cpp PgSessionHarness.cpp PgTestFixture.cpp
    LIBS bazashi_db bazashi_core)

bazashi_add_test(NAME tst_scriptrun_file LABEL integration
    SOURCES tst_scriptrun.cpp PgSessionHarness.cpp PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_tableddl_integration LABEL integration
    SOURCES tst_tableddl.cpp PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core)
