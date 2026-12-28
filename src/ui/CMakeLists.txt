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
    ColumnFactsFeed.cpp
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
    ResultCellDelegate.cpp
    ResultGrid.cpp
    ResultTableModel.cpp
    SafetyPrompt.cpp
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

# Omarchy's stock themes and its monospace font, compiled in so that a desktop
# without Omarchy looks the same as one with it. The files are Omarchy's own,
# byte for byte; resources/themes/README.md and resources/fonts/README.md say
# where each came from. Listed rather than globbed, so that adding a theme is a
# visible change to this file.
set(BAZASHI_BUNDLED_THEMES
    catppuccin catppuccin-latte ethereal everforest flexoki-light gruvbox
    hackerman jade-horse kanagawa last-horizon lumon lupine matte-black miasma
    nord osaka-jade retro-82 ristretto rose-pine solitude starship tokyo-night
    vantablack white)
set(bazashi_ui_resources)
foreach(theme IN LISTS BAZASHI_BUNDLED_THEMES)
    list(APPEND bazashi_ui_resources "resources/themes/${theme}/colors.toml")
endforeach()
list(APPEND bazashi_ui_resources
    resources/fonts/JetBrainsMonoNerdFont-Regular.ttf
    resources/fonts/JetBrainsMonoNerdFont-Bold.ttf
    resources/fonts/JetBrainsMonoNerdFont-Italic.ttf
    resources/fonts/JetBrainsMonoNerdFont-BoldItalic.ttf)
# Target form, not a .qrc in the source list: in a static library a .qrc's
# initialiser is dropped by the linker unless something calls
# Q_INIT_RESOURCE, and nothing would. Uncompressed because TrueType barely
# compresses, and because Typography hands the fonts to Qt in place, from the
# binary's read-only pages, instead of copying ten megabytes to the heap.
qt_add_resources(bazashi_ui bazashi_ui_bundled
    PREFIX "/bazashi"
    BASE resources
    OPTIONS --no-compress
    FILES ${bazashi_ui_resources})
