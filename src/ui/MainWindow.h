// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QMainWindow>

#include <memory>
#include <vector>

#include "app/WorkspaceStore.h"
#include "db/api/ConnectionConfig.h"

class QSplitter;
class QTabWidget;
class QTreeView;

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

class ConnectionDialog;
class EmptyState;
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

    [[nodiscard]] QueryTab* currentTab() const;
    [[nodiscard]] int tabCount() const;

    /// Restores the previous session: window geometry, splitter sizes, saved
    /// connections and their tabs. Called once, before the window is shown.
    void restoreWorkspace();

    /// Writes the current session back. Called on close. False if any write
    /// failed; the reason is WorkspaceStore::lastError().
    [[nodiscard]] bool saveWorkspace();

    [[nodiscard]] app::WorkspaceStore& workspace() noexcept { return m_workspace; }

public slots:
    void newConnection();
    void runCurrentTab() const;
    void cancelCurrentTab() const;
    void applyTheme();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void buildMenus();
    void updateWindowTitle();
    void testConnection(const db::ConnectionConfig& config, const QString& password);

    void updateEmptyState();

    QSplitter* m_splitter = nullptr;
    QWidget* m_sidebarStack = nullptr;
    QTreeView* m_sidebar = nullptr;
    EmptyState* m_sidebarEmpty = nullptr;
    SchemaTreeModel* m_schemaModel = nullptr;
    QTabWidget* m_tabs = nullptr;
    EmptyState* m_tabsEmpty = nullptr;
    QWidget* m_tabsStack = nullptr;
    ConnectionDialog* m_dialog = nullptr;

    std::vector<app::Connection*> m_connections;
    std::unique_ptr<app::Connection> m_testConnection;
    app::WorkspaceStore m_workspace;
    bool m_workspaceUsable = false;
};

} // namespace bazashi::ui
