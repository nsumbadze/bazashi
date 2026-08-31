// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QHash>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTreeView>
#include <QVBoxLayout>

#include "app/Connection.h"
#include "app/SecretStore.h"
#include "bazashi/branding.h"
#include "ui/CommandPalette.h"
#include "ui/ConnectionDialog.h"
#include "ui/EmptyState.h"
#include "ui/QueryTab.h"
#include "ui/SchemaTreeModel.h"
#include "ui/SqlEditor.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

QColor environmentColor(db::Environment environment) {
    switch (environment) {
    case db::Environment::Development:
        return Palette::developmentAccent();
    case db::Environment::Staging:
        return Palette::stagingAccent();
    case db::Environment::Production:
        return Palette::productionAccent();
    }
    return Palette::developmentAccent();
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    setWindowTitle(QString::fromUtf8(branding::kDisplayName));
    resize(1360, 860);

    m_sidebar = new QTreeView(this);
    m_sidebar->setHeaderHidden(true);
    m_sidebar->setUniformRowHeights(true);
    m_sidebar->setExpandsOnDoubleClick(false);

    m_schemaModel = new SchemaTreeModel(this);
    m_sidebar->setModel(m_schemaModel);

    connect(m_schemaModel,
            &SchemaTreeModel::loadFailed,
            this,
            [this](const QString& node, const QString& message) {
                statusBar()->showMessage(tr("Could not read %1: %2").arg(node, message), 8000);
            });

    // Double-clicking a table opens a new tab with a preview query already
    // written. It runs on the user's word, not automatically -- opening a tab
    // and executing without being asked is how clients surprise people on
    // production.
    connect(m_sidebar, &QTreeView::doubleClicked, this, [this](const QModelIndex& index) {
        const QString sql = m_schemaModel->previewStatementFor(index);
        if (sql.isEmpty()) {
            m_sidebar->setExpanded(index, !m_sidebar->isExpanded(index));
            return;
        }
        addQueryTab(m_schemaModel->connectionForIndex(index), sql);
    });

    // No button here on purpose: the main panel already offers the action, and
    // two identical calls to action side by side is clutter, not helpfulness.
    m_sidebarEmpty = new EmptyState(
        tr("No connections"), tr("Connections appear here, with their schemas and tables."), this);

    m_sidebarStack = new QWidget(this);
    m_sidebarStack->setMinimumWidth(220);
    auto* sidebarLayout = new QVBoxLayout(m_sidebarStack);
    sidebarLayout->setContentsMargins(0, 0, 0, 0);
    sidebarLayout->addWidget(m_sidebar);
    sidebarLayout->addWidget(m_sidebarEmpty);

    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);

    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this](int index) {
        QWidget* widget = m_tabs->widget(index);
        m_tabs->removeTab(index);
        widget->deleteLater();
        updateEmptyState();
    });

    m_tabsEmpty = new EmptyState(
        tr("Nothing open"),
        tr("Add a PostgreSQL connection to browse its schema and run queries. "
           "Your connection details are saved; the password goes to your system keyring."),
        this);
    m_tabsEmpty->setAction(tr("New connection…"), QKeySequence::New);
    connect(m_tabsEmpty, &EmptyState::actionTriggered, this, &MainWindow::newConnection);

    m_tabsStack = new QWidget(this);
    auto* tabsLayout = new QVBoxLayout(m_tabsStack);
    tabsLayout->setContentsMargins(0, 0, 0, 0);
    tabsLayout->addWidget(m_tabs);
    tabsLayout->addWidget(m_tabsEmpty);

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->addWidget(m_sidebarStack);
    m_splitter->addWidget(m_tabsStack);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({260, 1100});
    m_splitter->setChildrenCollapsible(false);

    setCentralWidget(m_splitter);
    registerCommands();
    buildMenus();
    statusBar()->setSizeGripEnabled(true);

    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) {
        updateWindowTitle();
        // Run and Cancel belong to whichever tab is in front, so switching
        // tabs is a context change like any other.
        m_commands.contextChanged();
    });

    connect(&ThemeManager::shared(), &ThemeManager::themeChanged, this, &MainWindow::applyTheme);
    updateEmptyState();
    applyTheme();
}

MainWindow::~MainWindow() {
    // Connections own sessions on I/O threads; tear them down before the
    // widgets that reference them.
    for (app::Connection* connection : m_connections) {
        delete connection;
    }
    m_connections.clear();
}

void MainWindow::addTabForCurrentConnection() {
    // A new tab joins the connection the current tab uses, or the first
    // open connection when there is no current tab.
    app::Connection* connection = nullptr;
    if (QueryTab* tab = currentTab()) {
        connection = tab->connection();
    } else if (!m_connections.empty()) {
        connection = m_connections.front();
    }
    addQueryTab(connection);
}

void MainWindow::registerCommands() {
    using app::Command;
    using app::CommandCategory;

    const auto hasConnection = [this] { return !m_connections.empty(); };
    const auto hasTab = [this] { return currentTab() != nullptr; };

    m_commands.add(Command{.id = QStringLiteral("connection.new"),
                           .title = tr("New connection…"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = QStringLiteral("Ctrl+N"),
                           .isEnabled = {},
                           .invoke = [this] { newConnection(); }});

    m_commands.add(Command{.id = QStringLiteral("connection.quit"),
                           .title = tr("Quit"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = QStringLiteral("Ctrl+Q"),
                           .isEnabled = {},
                           .invoke = [this] { close(); }});

    m_commands.add(Command{.id = QStringLiteral("query.newTab"),
                           .title = tr("New tab"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+T"),
                           .isEnabled = hasConnection,
                           .invoke = [this] { addTabForCurrentConnection(); }});

    m_commands.add(Command{.id = QStringLiteral("query.closeTab"),
                           .title = tr("Close tab"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+W"),
                           .isEnabled = hasTab,
                           .invoke = [this] { closeCurrentTab(); }});

    // Run and Cancel are mutually exclusive on purpose: one tab has at most
    // one execution in flight, so exactly one of the two is live at any moment
    // and the shortcut cannot do the wrong one.
    m_commands.add(Command{.id = QStringLiteral("query.run"),
                           .title = tr("Run statement"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Return"),
                           .isEnabled =
                               [this] {
                                   const QueryTab* tab = currentTab();
                                   return tab != nullptr && tab->connection() != nullptr &&
                                          !tab->isRunning();
                               },
                           .invoke = [this] { runCurrentTab(); }});

    m_commands.add(Command{.id = QStringLiteral("query.cancel"),
                           .title = tr("Cancel"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Esc"),
                           .isEnabled =
                               [this] {
                                   const QueryTab* tab = currentTab();
                                   return tab != nullptr && tab->isRunning();
                               },
                           .invoke = [this] { cancelCurrentTab(); }});

    m_commands.add(Command{.id = QStringLiteral("view.commandPalette"),
                           .title = tr("Command palette"),
                           .category = CommandCategory::View,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+P"),
                           .isEnabled = {},
                           .invoke = [this] { showCommandPalette(); }});
}

void MainWindow::buildMenus() {
    // One menu per category, in registration order, generated from the
    // registry. Adding a command to registerCommands() is therefore the only
    // step needed to reach the menu bar, the palette and the shortcut at once.
    QHash<int, QMenu*> menus;
    const auto menuFor = [this, &menus](app::CommandCategory category) {
        const int key = static_cast<int>(category);
        if (QMenu* existing = menus.value(key, nullptr)) {
            return existing;
        }
        QString title;
        switch (category) {
        case app::CommandCategory::Connection:
            title = tr("&Connection");
            break;
        case app::CommandCategory::Query:
            title = tr("&Query");
            break;
        case app::CommandCategory::View:
            title = tr("&View");
            break;
        }
        QMenu* menu = menuBar()->addMenu(title);
        menus.insert(key, menu);
        return menu;
    };

    for (const app::Command& command : m_commands.commands()) {
        QAction* action = menuFor(command.category)->addAction(command.title);
        if (!command.defaultShortcut.isEmpty()) {
            action->setShortcut(
                QKeySequence::fromString(command.defaultShortcut, QKeySequence::PortableText));
        }
        const QString id = command.id;
        connect(action, &QAction::triggered, this, [this, id] {
            // The action is disabled exactly when the command is, so this
            // cannot be refused here. The return value matters to the palette,
            // which can hold a selection the context has since invalidated.
            static_cast<void>(m_commands.invoke(id));
        });
        m_actions.insert(id, action);
    }

    connect(&m_commands,
            &app::CommandRegistry::contextInvalidated,
            this,
            &MainWindow::refreshCommandStates);
    refreshCommandStates();
}

void MainWindow::refreshCommandStates() {
    // Disabling the QAction disables its shortcut too, so a greyed menu entry
    // and a dead key are the same fact rather than two that can disagree.
    for (auto it = m_actions.cbegin(); it != m_actions.cend(); ++it) {
        it.value()->setEnabled(m_commands.isEnabled(it.key()));
    }
}

void MainWindow::showCommandPalette() {
    if (m_palette == nullptr) {
        m_palette = new CommandPalette(m_commands, this);
    }
    m_palette->openPalette();
}

void MainWindow::closeCurrentTab() {
    const int index = m_tabs->currentIndex();
    if (index < 0) {
        return;
    }
    QWidget* widget = m_tabs->widget(index);
    m_tabs->removeTab(index);
    delete widget;
    updateEmptyState();
    updateWindowTitle();
    m_commands.contextChanged();
}

void MainWindow::updateEmptyState() {
    // The empty states are shown instead of an empty tree and an empty tab bar,
    // which would leave the user with nothing to act on and no hint of what to
    // do next.
    const bool hasConnections = !m_connections.empty();
    m_sidebar->setVisible(hasConnections);
    m_sidebarEmpty->setVisible(!hasConnections);

    const bool hasTabs = m_tabs->count() > 0;
    m_tabs->setVisible(hasTabs);
    m_tabsEmpty->setVisible(!hasTabs);
}

void MainWindow::applyTheme() {
    ThemeManager::shared().apply();
    if (m_palette != nullptr) {
        m_palette->applyTheme();
    }
    m_sidebarEmpty->applyTheme();
    m_tabsEmpty->applyTheme();
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(i))) {
            tab->applyTheme();
        }
    }
    updateWindowTitle();
}

void MainWindow::updateWindowTitle() {
    const QString base = QString::fromUtf8(branding::kDisplayName);

    QueryTab* tab = currentTab();
    if (tab == nullptr || tab->connection() == nullptr) {
        setWindowTitle(base);
        return;
    }

    const db::ConnectionConfig& config = tab->connection()->config();
    QString title = QStringLiteral("%1 — %2").arg(config.name, base);

    // A production connection says so in the window title, so it is visible
    // even from a window list.
    if (config.environment == db::Environment::Production) {
        title = QStringLiteral("PRODUCTION — %1").arg(title);
    }
    setWindowTitle(title);
}

app::Connection* MainWindow::addConnection(const db::ConnectionConfig& config,
                                           const QString& password) {
    auto* connection = new app::Connection(config);
    m_connections.push_back(connection);

    connect(connection, &app::Connection::openFailed, this, [this](const core::Error& error) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(tr("Could not connect"));
        box.setText(error.message());
        // The next action is part of the error, not an afterthought: an error
        // that does not say what to do is half an error.
        box.setInformativeText(error.nextAction());
        box.exec();
    });

    m_schemaModel->addConnection(connection);
    connection->open(password);
    updateEmptyState();
    m_commands.contextChanged();
    return connection;
}

app::Connection* MainWindow::addSavedConnection(const db::ConnectionConfig& config) {
    auto* connection = new app::Connection(config);
    m_connections.push_back(connection);
    m_schemaModel->addConnection(connection);

    connect(connection, &app::Connection::openFailed, this, [this](const core::Error& error) {
        statusBar()->showMessage(tr("%1 — %2").arg(error.message(), error.nextAction()), 12000);
    });

    // The password is fetched asynchronously; the connection opens when it
    // arrives. A synchronous keyring read here would block the whole interface
    // on a locked keyring at startup, which is the worst possible moment.
    app::SecretStore& secrets = app::SecretStore::shared();
    const QString connectionId = config.id;

    connect(
        &secrets,
        &app::SecretStore::looked,
        connection,
        [connection, connectionId](const QString& id, const app::SecretResult& result) {
            if (id != connectionId) {
                return;
            }
            // NotFound and Unavailable both mean "no saved password"; the
            // server may still accept a .pgpass entry or peer authentication,
            // so the attempt is made either way.
            connection->open(result.isOk() ? result.value : QString());
        },
        Qt::SingleShotConnection);

    secrets.lookup(connectionId);
    updateEmptyState();
    m_commands.contextChanged();
    return connection;
}

QueryTab* MainWindow::addQueryTab(app::Connection* connection, const QString& sql) {
    auto* tab = new QueryTab(connection, this);
    if (!sql.isEmpty()) {
        tab->setText(sql);
    }

    const QString label = connection != nullptr ? connection->config().name : tr("No connection");
    const int index = m_tabs->addTab(tab, label);

    if (connection != nullptr) {
        // The environment colour is on the tab itself, so it is visible before
        // the user types rather than after they press Run.
        m_tabs->tabBar()->setTabTextColor(index,
                                          environmentColor(connection->config().environment));
    }

    // While a statement runs, Run must be unavailable and Cancel available.
    // Deriving both from one signal is what stops them from disagreeing.
    connect(tab, &QueryTab::runningChanged, this, [this](bool) { m_commands.contextChanged(); });

    m_tabs->setCurrentIndex(index);
    tab->editor()->setFocus();
    updateEmptyState();
    updateWindowTitle();
    m_commands.contextChanged();
    return tab;
}

QueryTab* MainWindow::currentTab() const {
    return qobject_cast<QueryTab*>(m_tabs->currentWidget());
}

int MainWindow::tabCount() const {
    return m_tabs->count();
}

void MainWindow::runCurrentTab() const {
    if (QueryTab* tab = currentTab()) {
        tab->run();
    }
}

void MainWindow::cancelCurrentTab() const {
    if (QueryTab* tab = currentTab()) {
        tab->cancel();
    }
}

void MainWindow::testConnection(const db::ConnectionConfig& config, const QString& password) {
    // A real connection, opened and closed. "Test" that only validated the form
    // would be worse than no test at all.
    m_testConnection = std::make_unique<app::Connection>(config);

    connect(m_testConnection.get(), &app::Connection::opened, this, [this] {
        if (m_dialog != nullptr) {
            m_dialog->showTestResult(
                true,
                tr("Connected. PostgreSQL %1.")
                    .arg(m_testConnection->capabilities().serverVersionString()));
        }
        m_testConnection->close();
    });

    connect(m_testConnection.get(),
            &app::Connection::openFailed,
            this,
            [this](const core::Error& error) {
                if (m_dialog == nullptr) {
                    return;
                }
                // The real diagnostic, with SQLSTATE only when PostgreSQL
                // supplied one -- most connection failures never reach a
                // backend and have none.
                QString message = error.toDisplayString();
                if (!error.nextAction().isEmpty()) {
                    message += QStringLiteral("\n") + error.nextAction();
                }
                m_dialog->showTestResult(false, message);
            });

    m_dialog->showTestInProgress();
    m_testConnection->open(password);
}

void MainWindow::newConnection() {
    ConnectionDialog dialog(this);
    m_dialog = &dialog;

    connect(&dialog,
            &ConnectionDialog::testRequested,
            this,
            [this](const db::ConnectionConfig& config, const QString& password) {
                testConnection(config, password);
            });

    const int result = dialog.exec();
    m_dialog = nullptr;
    m_testConnection.reset();

    if (result != QDialog::Accepted) {
        return;
    }

    const db::ConnectionConfig config = dialog.config();
    const QString validationError = config.validationError();
    if (!validationError.isEmpty()) {
        QMessageBox::warning(this, tr("Incomplete connection"), validationError);
        return;
    }

    // Saved to the workspace so it comes back next launch, and to the keyring
    // so its password does -- two different stores, on purpose.
    if (m_workspaceUsable &&
        !m_workspace.saveConnection(config, static_cast<int>(m_connections.size()))) {
        // The connection still opens; it just will not come back next launch.
        // Saying so now beats a silent disappearance after a restart.
        QMessageBox::warning(this,
                             tr("Connection not saved"),
                             tr("The connection works, but could not be written to the "
                                "workspace: %1\n\nIt will not reappear after a restart. "
                                "Check that %2 is writable.")
                                 .arg(m_workspace.lastError(), m_workspace.path()));
    }

    // Saved to the keyring, never to the workspace file. An empty password is
    // not stored at all -- there would be nothing to remember, and an empty
    // entry would mask a .pgpass entry that does work.
    if (!dialog.password().isEmpty()) {
        app::SecretStore::shared().store(
            config.id, tr("%1 (%2)").arg(config.name, config.displayTarget()), dialog.password());
    }

    app::Connection* connection = addConnection(config, dialog.password());
    addQueryTab(connection, QStringLiteral("SELECT version();"));
}

// --- workspace -------------------------------------------------------------

void MainWindow::restoreWorkspace() {
    const QString path = app::WorkspaceStore::defaultPath();
    app::WorkspaceOpenResult result = m_workspace.open(path);

    if (result.outcome == app::WorkspaceOutcome::Corrupt) {
        // Asked, never assumed. Moving a workspace aside is destructive, and
        // doing it automatically in response to a problem we may have
        // misdiagnosed is how a client eats someone's saved connections.
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(tr("Damaged workspace"));
        box.setText(result.error.message());
        box.setInformativeText(result.error.nextAction());
        QPushButton* startFresh = box.addButton(tr("Start fresh"), QMessageBox::AcceptRole);
        box.addButton(tr("Continue without saving"), QMessageBox::RejectRole);
        box.exec();

        if (box.clickedButton() == startFresh) {
            result = m_workspace.moveAsideAndRecreate(path);
            if (result.isUsable()) {
                statusBar()->showMessage(
                    tr("The damaged workspace was kept at %1.").arg(result.backupPath), 15000);
            }
        }
    }

    m_workspaceUsable = result.isUsable();
    if (!m_workspaceUsable) {
        // The application still works; it just will not remember anything.
        // Saying so beats a silent failure the user only discovers next launch.
        statusBar()->showMessage(
            tr("Workspace unavailable — this session will not be remembered. %1")
                .arg(result.error.nextAction()),
            15000);
        return;
    }

    const QByteArray geometry = m_workspace.layoutState(QStringLiteral("window.geometry"));
    if (!geometry.isEmpty()) {
        restoreGeometry(geometry);
    }
    const QByteArray splitter = m_workspace.layoutState(QStringLiteral("main.splitter"));
    if (!splitter.isEmpty()) {
        m_splitter->restoreState(splitter);
    }

    QHash<QString, app::Connection*> byId;
    for (const db::ConnectionConfig& config : m_workspace.connections()) {
        byId.insert(config.id, addSavedConnection(config));
    }

    int currentIndex = -1;
    for (const app::TabState& tab : m_workspace.tabs()) {
        QueryTab* restored = addQueryTab(byId.value(tab.connectionId), tab.sql);
        restored->setCursorPosition(tab.cursorPosition);
        restored->restoreSplitterState(tab.splitterState);
        if (tab.isCurrent) {
            currentIndex = m_tabs->indexOf(restored);
        }
    }
    if (currentIndex >= 0) {
        m_tabs->setCurrentIndex(currentIndex);
    }

    updateEmptyState();
    updateWindowTitle();
}

bool MainWindow::saveWorkspace() {
    if (!m_workspaceUsable) {
        return false;
    }

    // Every write is attempted even after one fails: a workspace that restores
    // its tabs but not its splitter is worth more than one that gives up at
    // the first error. The failure is reported once, at the end.
    bool ok = m_workspace.setLayoutState(QStringLiteral("window.geometry"), saveGeometry());
    ok = m_workspace.setLayoutState(QStringLiteral("main.splitter"), m_splitter->saveState()) && ok;

    int order = 0;
    for (const app::Connection* connection : m_connections) {
        ok = m_workspace.saveConnection(connection->config(), order++) && ok;
    }

    QList<app::TabState> tabs;
    tabs.reserve(m_tabs->count());
    for (int index = 0; index < m_tabs->count(); ++index) {
        auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(index));
        if (tab == nullptr) {
            continue;
        }
        tabs.append(app::TabState{.connectionId = tab->connection() != nullptr
                                                      ? tab->connection()->config().id
                                                      : QString(),
                                  .position = index,
                                  .sql = tab->text(),
                                  .cursorPosition = tab->cursorPosition(),
                                  .splitterState = tab->splitterState(),
                                  .isCurrent = index == m_tabs->currentIndex()});
    }
    ok = m_workspace.replaceTabs(tabs) && ok;
    return ok;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (m_workspaceUsable && !saveWorkspace()) {
        // Last chance to say it: after this the window is gone and the session
        // the user expects back on relaunch is not there.
        QMessageBox::warning(this,
                             tr("Workspace not saved"),
                             tr("This session could not be written to the workspace: %1\n\n"
                                "Tabs and layout may not come back next launch. Check that "
                                "%2 is writable and has free space.")
                                 .arg(m_workspace.lastError(), m_workspace.path()));
    }
    QMainWindow::closeEvent(event);
}

} // namespace bazashi::ui
