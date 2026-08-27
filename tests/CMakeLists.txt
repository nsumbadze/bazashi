# SPDX-License-Identifier: GPL-3.0-or-later
#
# Tests are labelled so you can run only what is relevant to a change:
#
#   unit         no database, no display. Always runnable, always fast.
#   gui          needs a Qt platform plugin; forced to offscreen.
#   integration  needs BAZASHI_TEST_PG_DSN; skips cleanly without it.
#   perf         records the budgets in docs/07-performance-budgets.md.
#
# Every test runs with XDG_CONFIG_HOME and XDG_DATA_HOME pointed into its own
# temporary directory. A test must never read or modify the developer's real
# connections, workspace or keyring.

add_library(bazashi_test_support STATIC
    support/TestSupport.cpp
)
target_include_directories(bazashi_test_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(bazashi_test_support PUBLIC Qt6::Core Qt6::Network Qt6::Test)
bazashi_set_warnings(bazashi_test_support)

# bazashi_add_test(NAME tst_thing LABEL unit SOURCES ... LIBS ...)
function(bazashi_add_test)
    cmake_parse_arguments(T "" "NAME;LABEL" "SOURCES;LIBS" ${ARGN})

    add_executable(${T_NAME} ${T_SOURCES})
    target_link_libraries(${T_NAME} PRIVATE bazashi_test_support Qt6::Test ${T_LIBS})
    bazashi_set_warnings(${T_NAME})

    add_test(NAME ${T_NAME} COMMAND ${T_NAME})
    set_tests_properties(${T_NAME} PROPERTIES
        LABELS "${T_LABEL}"
        TIMEOUT 600
        ENVIRONMENT "BAZASHI_TEST_ISOLATED_HOME=1")

    if(T_LABEL STREQUAL "gui" OR T_LABEL STREQUAL "perf")
        set_property(TEST ${T_NAME} APPEND PROPERTY
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()

    # BAZASHI_TEST_PG_DSN is read from the ambient environment at run time, not
    # baked in at configure time -- pointing the suite at a different server must
    # not require reconfiguring. SKIP_RETURN_CODE makes a run without a database
    # show as *skipped* rather than *passed*: Qt Test exits 0 even when every
    # function calls QSKIP, and a green tick meaning "nothing ran" is worse than
    # a red one.
    if(T_LABEL STREQUAL "integration" OR T_LABEL STREQUAL "perf")
        set_property(TEST ${T_NAME} PROPERTY SKIP_RETURN_CODE 77)
    endif()
endfunction()

add_subdirectory(unit)
add_subdirectory(gui)
add_subdirectory(integration)
add_subdirectory(perf)
