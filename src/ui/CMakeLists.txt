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

# Omarchy's stock themes, compiled in so that a desktop without Omarchy can use
# the same ones. The files are Omarchy's own, byte for byte;
# resources/themes/README.md says where each came from. Listed rather than
# globbed, so that adding a theme is a visible change to this file.
set(BAZASHI_BUNDLED_THEMES
    catppuccin catppuccin-latte ethereal everforest flexoki-light gruvbox
    hackerman jade-horse kanagawa last-horizon lumon lupine matte-black miasma
    nord osaka-jade retro-82 ristretto rose-pine solitude starship tokyo-night
    vantablack white)
set(bazashi_ui_resources)
foreach(theme IN LISTS BAZASHI_BUNDLED_THEMES)
    list(APPEND bazashi_ui_resources "resources/themes/${theme}/colors.toml")
endforeach()
# Target form, not a .qrc in the source list: in a static library a .qrc's
# initialiser is dropped by the linker unless something calls
# Q_INIT_RESOURCE, and nothing would.
qt_add_resources(bazashi_ui bazashi_ui_bundled
    PREFIX "/bazashi"
    BASE resources
    FILES ${bazashi_ui_resources})
