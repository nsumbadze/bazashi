# SPDX-License-Identifier: GPL-3.0-or-later

bazashi_add_test(NAME tst_sqlfiletabs LABEL gui
    SOURCES tst_sqlfiletabs.cpp
    LIBS bazashi_ui bazashi_branding)

bazashi_add_test(NAME tst_mainwindow LABEL gui
    SOURCES tst_mainwindow.cpp
    LIBS bazashi_ui bazashi_branding SQLite::SQLite3)

# No server: the manager's job is the lifecycle -- announce, hold, forget --
# and the connection it holds never has to reach anything for that to be
# testable. Removal used to have no test at all, which is how a cached
# completion catalog outlived the connection it was keyed by.
bazashi_add_test(NAME tst_connectionmanager LABEL gui
    SOURCES tst_connectionmanager.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_resulttablemodel LABEL gui
    SOURCES tst_resulttablemodel.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)

bazashi_add_test(NAME tst_theme LABEL gui
    SOURCES tst_theme.cpp
    LIBS bazashi_ui bazashi_core)
target_compile_definitions(tst_theme PRIVATE
    "BAZASHI_FIXTURE_DIR=\"${CMAKE_SOURCE_DIR}/tests/fixtures\""
    "BAZASHI_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")

# Needs a database, so it carries the integration label and its skip behaviour
# rather than the gui one -- but it runs offscreen like every other GUI test.
bazashi_add_test(NAME tst_verticalpath LABEL integration
    SOURCES tst_verticalpath.cpp ../integration/PgTestFixture.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)
target_include_directories(tst_verticalpath PRIVATE "${CMAKE_SOURCE_DIR}/tests/integration")
set_property(TEST tst_verticalpath APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

bazashi_add_test(NAME tst_schematree LABEL integration
    SOURCES tst_schematree.cpp ../integration/PgTestFixture.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)
target_include_directories(tst_schematree PRIVATE "${CMAKE_SOURCE_DIR}/tests/integration")
set_property(TEST tst_schematree APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Labelled gui rather than unit: it needs a session bus and a running Secret
# Service, both of which belong to a desktop session.
bazashi_add_test(NAME tst_secretstore LABEL gui
    SOURCES tst_secretstore.cpp
    LIBS bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_workspacerestore LABEL integration
    SOURCES tst_workspacerestore.cpp ../integration/PgTestFixture.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)
target_include_directories(tst_workspacerestore PRIVATE "${CMAKE_SOURCE_DIR}/tests/integration")
set_property(TEST tst_workspacerestore APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

bazashi_add_test(NAME tst_commandpalette LABEL gui
    SOURCES tst_commandpalette.cpp
    LIBS bazashi_ui bazashi_app bazashi_core)

bazashi_add_test(NAME tst_connectionicons LABEL gui
    SOURCES tst_connectionicons.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)

bazashi_add_test(NAME tst_headerbar LABEL gui
    SOURCES tst_headerbar.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_browse LABEL integration
    SOURCES tst_browse.cpp ../integration/PgTestFixture.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)
target_include_directories(tst_browse PRIVATE "${CMAKE_SOURCE_DIR}/tests/integration")
set_property(TEST tst_browse APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Needs both a database and a Secret Service, and skips cleanly without either.
bazashi_add_test(NAME tst_credentialpath LABEL integration
    SOURCES tst_credentialpath.cpp ../integration/PgTestFixture.cpp
    LIBS bazashi_app bazashi_db bazashi_core SQLite::SQLite3 Qt6::Widgets)
target_include_directories(tst_credentialpath PRIVATE "${CMAKE_SOURCE_DIR}/tests/integration")
set_property(TEST tst_credentialpath APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

bazashi_add_test(NAME tst_connectiondialog LABEL gui
    SOURCES tst_connectiondialog.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)

bazashi_add_test(NAME tst_editoverlay LABEL gui
    SOURCES tst_editoverlay.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)

bazashi_add_test(NAME tst_exportui LABEL gui
    SOURCES tst_exportui.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)

bazashi_add_test(NAME tst_schematreedelegate LABEL gui
    SOURCES tst_schematreedelegate.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)

# No database: the menu is handed the column's state and reports what the user
# asked for, and the header is handed the marks. What needs a server is in
# tst_browse.
bazashi_add_test(NAME tst_resultgrid LABEL gui
    SOURCES tst_resultgrid.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)

bazashi_add_test(NAME tst_columnmenu LABEL gui
    SOURCES tst_columnmenu.cpp
    LIBS bazashi_ui bazashi_db bazashi_core)

bazashi_add_test(NAME tst_completionui LABEL integration
    SOURCES tst_completionui.cpp ../integration/PgTestFixture.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)
target_include_directories(tst_completionui PRIVATE "${CMAKE_SOURCE_DIR}/tests/integration")
set_property(TEST tst_completionui APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

bazashi_add_test(NAME tst_servertext LABEL gui
    SOURCES tst_servertext.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)
target_compile_definitions(tst_servertext PRIVATE
    "BAZASHI_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")

bazashi_add_test(NAME tst_clipboard LABEL gui
    SOURCES tst_clipboard.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)

# No server: the panel's job before a run -- check, refuse, ask, save the log
# -- is all reachable with a connection that is never opened.
bazashi_add_test(NAME tst_scripttab LABEL gui
    SOURCES tst_scripttab.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)

# Also without a server: a run's results reach the panel through its public
# onProgress, which is all an export of them needs.
# A production connection to a stand-in server, to see what is asked and what
# is sent.
bazashi_add_test(NAME tst_safetyprompt LABEL gui
    SOURCES tst_safetyprompt.cpp ../support/FakePgServer.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core Qt6::Network)

# Starts the application itself, so it needs a platform plugin.
bazashi_add_test(NAME tst_processhardening LABEL gui
    SOURCES tst_processhardening.cpp
    LIBS bazashi_app bazashi_db bazashi_core)
target_compile_definitions(tst_processhardening PRIVATE
    "BAZASHI_BINARY=\"$<TARGET_FILE:bazashi>\"")
add_dependencies(tst_processhardening bazashi)

bazashi_add_test(NAME tst_scriptexport LABEL gui
    SOURCES tst_scriptexport.cpp
    LIBS bazashi_ui bazashi_app bazashi_db bazashi_core)

# Its own process because Typography::shared() resolves once per process: this
# one starts with no system fonts at all, the way Ubuntu has no Nerd Font, and
# reads src/ui for every icon code point the interface draws.
bazashi_add_test(NAME tst_typography LABEL gui
    SOURCES tst_typography.cpp
    LIBS bazashi_ui bazashi_core)
target_compile_definitions(tst_typography PRIVATE
    "BAZASHI_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")

# Its own process because what it guards against is chosen before QApplication
# exists: it starts with QT_STYLE_OVERRIDE naming a different style.
bazashi_add_test(NAME tst_platformtheme LABEL gui
    SOURCES tst_platformtheme.cpp
    LIBS bazashi_ui bazashi_core)
