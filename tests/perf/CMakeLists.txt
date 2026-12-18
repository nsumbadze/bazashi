# SPDX-License-Identifier: GPL-3.0-or-later
#
# Regression budgets, not gates. Every number is recorded on every run; only an
# egregious breach fails. See docs/07-performance-budgets.md for why.

bazashi_add_test(NAME tst_resultbudgets LABEL perf
    SOURCES tst_resultbudgets.cpp ../integration/PgSessionHarness.cpp
            ../integration/PgTestFixture.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)
target_include_directories(tst_resultbudgets PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../integration")

bazashi_add_test(NAME tst_idlefootprint LABEL perf
    SOURCES tst_idlefootprint.cpp ../integration/PgTestFixture.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)
target_include_directories(tst_idlefootprint PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../integration")
set_property(TEST tst_idlefootprint APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

bazashi_add_test(NAME tst_completionspeed LABEL perf
    SOURCES tst_completionspeed.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_catalogspeed LABEL perf
    SOURCES tst_catalogspeed.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)
set_property(TEST tst_catalogspeed APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

bazashi_add_test(NAME tst_scriptbudgets LABEL perf
    SOURCES tst_scriptbudgets.cpp ../integration/PgSessionHarness.cpp
            ../integration/PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core Qt6::Network)
target_include_directories(tst_scriptbudgets PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../integration")

bazashi_add_test(NAME tst_scriptcheckspeed LABEL perf
    SOURCES tst_scriptcheckspeed.cpp
    LIBS bazashi_core)

bazashi_add_test(NAME tst_importbudgets LABEL perf
    SOURCES tst_importbudgets.cpp ../integration/PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core)
target_include_directories(tst_importbudgets PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../integration")

bazashi_add_test(NAME tst_resultscroll LABEL perf
    SOURCES tst_resultscroll.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)
set_property(TEST tst_resultscroll APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
