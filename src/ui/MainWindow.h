// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QList>
#include <QMainWindow>

#include <memory>
#include <optional>
#include <vector>

#include "app/CommandRegistry.h"
#include "app/Settings.h"
#include "app/WorkspaceStore.h"
#include "db/api/ConnectionConfig.h"
#include "db/api/ResultExport.h"
#include "db/api/TableQuery.h"

class QAction;
class QLabel;
class QPoint;
class QSplitter;
class QTabWidget;
class QLineEdit;
class QToolButton;
class QTreeView;

namespace bazashi::app {
class CompletionCatalog;
class Connection;
} // namespace bazashi::app

namespace bazashi::ui {

class CommandPalette;
class ConnectionDialog;
class DatabasePicker;
class EmptyState;
class SchemaPicker;
class SettingsDialog;
class ShortcutHelp;
class TableTab;
class HeaderBar;
class ResultTableModel;
class QueryTab;
class SchemaTreeModel;

/// The application shell: sidebar on the left, editor tabs on the right.
///
/// The default layout is meant to be useful with no configuration at all, which
/// is why there is one and only one arrangement here rather than a dock system.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    /// Opens a connection and gives it a first tab. Returns the connection so
    /// that startup restore can attach saved tabs to it.
    app::Connection* addConnection(const db::ConnectionConfig& config, const QString& password);

    /// Opens a saved connection, fetching its password from the keyring first.
    /// The connection is created immediately so the sidebar can show it, and
    /// opened when the secret arrives.
    app::Connection* addSavedConnection(const db::ConnectionConfig& config);

    QueryTab* addQueryTab(app::Connection* connection, const QString& sql = {});

    /// Opens a browse tab for one relation. Returns null when there is no
    /// connection to browse it on.
    TableTab* addTableTab(app::Connection* connection,
                          const QString& schema,
                          const QString& relation,
                          const std::optional<db::ColumnFilter>& filter = std::nullopt);

    [[nodiscard]] QueryTab* currentTab() const;
    /// The tab at a position in the tab bar, or nullptr when out of range.
    [[nodiscard]] QueryTab* tabAt(int index) const;
    /// Any tab at a position, query console or browse view.
    [[nodiscard]] QWidget* tabAtIndex(int index) const;
    /// Brings a tab to the front. Used by tests to put a specific tab in the
    /// position the commands read from.
    void setCurrentTab(QueryTab* tab);
    [[nodiscard]] int tabCount() const;

    /// Restores the previous session: window geometry, splitter sizes, saved
    /// connections and their tabs. Called once, before the window is shown.
    void restoreWorkspace();

    /// Writes the current session back. Called on close. False if any write
    /// failed; the reason is WorkspaceStore::lastError().
    [[nodiscard]] bool saveWorkspace();

    [[nodiscard]] app::WorkspaceStore& workspace() noexcept { return m_workspace; }

    /// Every user-invocable action. Menus and the palette are generated from
    /// it, and tests drive the window through it rather than through widgets.
    [[nodiscard]] app::CommandRegistry& commands() noexcept { return m_commands; }

    /// Not named palette(): QWidget already has one, and a shadowing
    /// accessor for an unrelated thing is a trap for the next reader.
    [[nodiscard]] CommandPalette* commandPalette() const noexcept { return m_palette; }

    /// The connection tree. Exposed for tests, which drive selection and read
    /// row visibility -- neither of which is reachable through a command.
    [[nodiscard]] QTreeView* sidebar() const noexcept { return m_sidebar; }
    [[nodiscard]] QLineEdit* sidebarFilter() const noexcept { return m_sidebarFilter; }

public slots:
    void newConnection();
    /// Opens the properties of the connection selected in the sidebar, or of
    /// the current tab's connection when the sidebar has no selection.
    void editSelectedConnection();
    /// Closes a connection and forgets it: workspace row, keyring entry, tabs.
    void removeSelectedConnection();
    /// Drops the selected connection's sessions and opens them again.
    void reconnectSelected();
    /// The same, for a named connection. Saving new connection settings goes
    /// through here rather than through the selection, which by then may have
    /// moved somewhere else entirely.
    void reconnect(app::Connection* connection);
    /// Opens further databases from the selected connection's server.
    void openMoreDatabases();
    /// Chooses which of the server's schemas the sidebar lists.
    void chooseSchemas();
    void showCommandPalette();
    /// Reveals the sidebar's filter box and puts the cursor in it.
    void focusSidebarFilter();
    void showSettings();
    /// Every key the application answers to, on one page.
    void showShortcuts();
    /// Writes the current tab's loaded rows to a file.
    void exportCurrentResult();
    /// Reads a CSV file into the relation the user is pointing at.
    void importIntoSelectedRelation();
    /// Reads a relation again, in full, straight into a file. Nothing is held
    /// in memory beyond one chunk, which is what makes it offerable on a table
    /// far larger than the grid could show.
    void exportWholeTable(TableTab& tab, const QString& path, const db::ExportOptions& options);
    /// Writes the selected connection's whole database with pg_dump.
    void dumpSelectedDatabase();
    /// Restores a dump into the selected connection's database.
    void restoreIntoSelectedDatabase();
    /// Browses the relation selected in the sidebar.
    void browseSelectedRelation();
    void closeCurrentTab();
    void nextTab();
    void previousTab();
    void runCurrentTab() const;
    void cancelCurrentTab() const;
    void applyTheme();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void registerCommands();
    void buildActions();
    /// Re-asks the registry which commands are usable and greys the rest.
    void refreshCommandStates();
    void addTabForCurrentConnection();
    /// Puts a real close button on a tab. See the comment where tabs are
    /// created: the stylesheet subcontrol could only ever be an image.
    void installCloseButton(int index);
    void updateWindowTitle();
    void updateHeader();
    /// The connection of whichever tab is in front, of either kind.
    [[nodiscard]] app::Connection* currentTabConnection() const;
    /// The result model of whichever tab is in front, of either kind.
    [[nodiscard]] ResultTableModel* currentResultModel() const;
    /// The relation the user is acting on: the browse tab in front first, then
    /// the sidebar selection. Empty schema when there is neither.
    [[nodiscard]] db::TableQuery targetRelation() const;
    /// Pushes the preferences that change how things look into the theme.
    void applySettings();
    [[nodiscard]] QString tabLabelFor(const app::Connection* connection) const;
    /// The connection the user is acting on: the sidebar selection first, the
    /// current tab second. Null when there is neither.
    [[nodiscard]] app::Connection* selectedConnection() const;
    void showSidebarMenu(const QPoint& position);
    /// Hides the rows that do not match, keeping the ancestors of the ones
    /// that do. Only what has been loaded can be filtered -- the tree fetches
    /// on expand, and filtering must not turn one keystroke into a hundred
    /// catalog queries.
    void applySidebarFilter(const QString& query);
    bool filterSidebarNode(const QModelIndex& index, const QString& query, bool ancestorMatched);
    /// Builds the title row: the label, the toolbar and the filter box.
    [[nodiscard]] QWidget* buildSidebarHeader();
    void wireConnection(app::Connection* connection);
    /// Finds the password by policy -- memory, keyring or a prompt -- and
    /// opens the connection with it. Shared by startup restore and Reconnect,
    /// so the two cannot disagree about where a password comes from.
    void openWithStoredPassword(app::Connection* connection);
    void refreshConnectionPresentation(const app::Connection* connection);
    void testConnection(const db::ConnectionConfig& config, const QString& password);
    /// Stores the password wherever the connection's policy says it belongs.
    /// The password already held for a connection, if any. Only the in-memory
    /// one: the keyring is read asynchronously elsewhere, and blocking on it
    /// here would freeze the interface on a locked keyring.
    [[nodiscard]] static QString passwordFor(const db::ConnectionConfig& config);
    static void rememberPassword(const db::ConnectionConfig& config, const QString& password);
    [[nodiscard]] QString askForPassword(const db::ConnectionConfig& config);

    void updateEmptyState();

    QSplitter* m_splitter = nullptr;
    QWidget* m_sidebarStack = nullptr;
    QTreeView* m_sidebar = nullptr;
    QLabel* m_sidebarTitle = nullptr;
    QLineEdit* m_sidebarFilter = nullptr;
    QList<QToolButton*> m_sidebarButtons;
    EmptyState* m_sidebarEmpty = nullptr;
    SchemaTreeModel* m_schemaModel = nullptr;
    QTabWidget* m_tabs = nullptr;
    EmptyState* m_tabsEmpty = nullptr;
    QWidget* m_tabsStack = nullptr;
    HeaderBar* m_header = nullptr;
    ConnectionDialog* m_dialog = nullptr;
    CommandPalette* m_palette = nullptr;

    app::CommandRegistry m_commands;
    QHash<QString, QAction*> m_actions;

    std::vector<app::Connection*> m_connections;
    /// One catalog of suggestible names per connection, read once and reused
    /// by every console on it -- the alternative is a catalog query per tab.
    QHash<const app::Connection*, app::CompletionCatalog*> m_catalogs;
    std::unique_ptr<app::Connection> m_testConnection;
    app::WorkspaceStore m_workspace;
    std::unique_ptr<app::Settings> m_settings;
    bool m_workspaceUsable = false;
};

} // namespace bazashi::ui
