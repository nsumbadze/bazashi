# SPDX-License-Identifier: GPL-3.0-or-later
#
# Regression budgets, not gates. Every number is recorded on every run; only an
# egregious breach fails. See docs/07-performance-budgets.md for why.

bazashi_add_test(NAME tst_resultbudgets LABEL perf
    SOURCES tst_resultbudgets.cpp ../integration/PgSessionHarness.cpp
            ../integration/PgTestFixture.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)
target_include_directories(tst_resultbudgets PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../integration")
