# SPDX-License-Identifier: GPL-3.0-or-later

add_library(bazashi_ui STATIC
    AppStyle.cpp
    MainWindow.cpp
    ColumnMenu.cpp
    CommandPalette.cpp
    ClipboardCommands.cpp
    ConnectionDialog.cpp
    ConnectionManager.cpp
    ConnectionIcons.cpp
    DataActions.cpp
    DatabasePicker.cpp
    DialogRunner.cpp
    EmptyState.cpp
    GridHeader.cpp
    HeaderBar.cpp
    DumpDialog.cpp
    ExportDialog.cpp
    ExportRunner.cpp
    HistoryDialog.cpp
    ImportDialog.cpp
    PlanView.cpp
    PlainText.cpp
    QueryTab.cpp
    ResultGrid.cpp
    ResultTableModel.cpp
    SchemaPicker.cpp
    Sidebar.cpp
    SchemaTreeDelegate.cpp
    SchemaTreeModel.cpp
    ScriptLogModel.cpp
    ScriptNoticeModel.cpp
    ScriptTab.cpp
    SettingsDialog.cpp
    ShortcutHelp.cpp
    SqlCompleter.cpp
    SqlEditor.cpp
    StatusStrip.cpp
    SqlHighlighter.cpp
    StyleAssets.cpp
    StructureDialog.cpp
    TableTab.cpp
    Theme.cpp
    WrapAround.cpp
)

target_include_directories(bazashi_ui PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(bazashi_ui
    PUBLIC  bazashi_core bazashi_db bazashi_app Qt6::Widgets
    PRIVATE bazashi_branding)
bazashi_set_warnings(bazashi_ui)
