// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QHash>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeView>
#include <QUuid>
#include <QVBoxLayout>

#include "app/CompletionCatalog.h"
#include "app/Connection.h"
#include "app/SecretStore.h"
#include "bazashi/branding.h"
#include "core/Fuzzy.h"
#include "ui/CommandPalette.h"
#include "ui/ConnectionDialog.h"
#include "ui/ConnectionIcons.h"
#include "ui/DatabasePicker.h"
#include "ui/DumpDialog.h"
#include "ui/EmptyState.h"
#include "ui/ExportDialog.h"
#include "ui/ExportRunner.h"
#include "ui/HeaderBar.h"
#include "ui/ImportDialog.h"
#include "ui/QueryTab.h"
#include "ui/ResultTableModel.h"
#include "ui/SchemaPicker.h"
#include "ui/SchemaTreeDelegate.h"
#include "ui/SchemaTreeModel.h"
#include "ui/SettingsDialog.h"
#include "ui/ShortcutHelp.h"
#include "ui/SqlEditor.h"
#include "ui/TableTab.h"
#include "ui/Theme.h"

namespace bazashi::ui {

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
    m_sidebar->setItemDelegate(new SchemaTreeDelegate(m_sidebar));
    m_sidebar->setIndentation(14);
    m_sidebar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_sidebar, &QTreeView::customContextMenuRequested, this, &MainWindow::showSidebarMenu);

    // "?" from the tree, where there is nothing to type into.
    auto* help = new QShortcut(QKeySequence(Qt::Key_Question), m_sidebar);
    help->setContext(Qt::WidgetShortcut);
    connect(help, &QShortcut::activated, this, &MainWindow::showShortcuts);
    connect(m_sidebar->selectionModel(),
            &QItemSelectionModel::currentChanged,
            this,
            [this](const QModelIndex&, const QModelIndex&) { m_commands.contextChanged(); });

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
        // Double-clicking a table browses it. That is what a double click on a
        // table means everywhere else, and it is the fastest path to the thing
        // most sessions start with: looking at some rows.
        const SchemaTreeModel::RelationRef ref = m_schemaModel->relationForIndex(index);
        if (!ref.relation.isEmpty()) {
            addTableTab(m_schemaModel->connectionForIndex(index), ref.schema, ref.relation);
            return;
        }
        const QString sql = m_schemaModel->previewStatementFor(index);
        if (sql.isEmpty()) {
            m_sidebar->setExpanded(index, !m_sidebar->isExpanded(index));
            return;
        }
        addQueryTab(m_schemaModel->connectionForIndex(index), sql);
    });

    // No button here on purpose: the main panel already offers the action, and
    // two identical calls to action side by side is clutter, not helpfulness.
    // Compact: a second full-sized composition beside the main one would be
    // two things competing to be the first thing read.
    m_sidebarEmpty =
        new EmptyState(tr("No connections"), tr("They will appear here with their schemas."), this);
    m_sidebarEmpty->setCompact(true);

    m_sidebarStack = new QWidget(this);
    m_sidebarStack->setObjectName(QStringLiteral("sidebarPanel"));
    m_sidebarStack->setMinimumWidth(220);
    auto* sidebarLayout = new QVBoxLayout(m_sidebarStack);
    sidebarLayout->setContentsMargins(0, 0, 0, 0);
    sidebarLayout->setSpacing(0);
    sidebarLayout->addWidget(buildSidebarHeader());
    sidebarLayout->addWidget(m_sidebar);
    sidebarLayout->addWidget(m_sidebarEmpty);

    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    // Not setTabsClosable: that draws QTabBar::close-button, which can only be
    // filled with an image, and a generated PNG scaled into a 14px subcontrol
    // never looked like anything but a smudge. A real button per tab is styled
    // by the same stylesheet as everything else and is a proper click target.
    m_tabs->setTabsClosable(false);
    m_tabs->setMovable(true);
    // Left-aligned and never stretched: Qt spreads tabs across the full width
    // by default, which puts two consoles in the middle of the window with a
    // gulf on either side and no hint that the row is a tab bar at all.
    m_tabs->tabBar()->setExpanding(false);
    m_tabs->tabBar()->setElideMode(Qt::ElideRight);
    m_tabs->tabBar()->setUsesScrollButtons(true);

    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this](int index) {
        QWidget* widget = m_tabs->widget(index);
        m_tabs->removeTab(index);
        widget->deleteLater();
        updateEmptyState();
    });

    m_tabsEmpty = new EmptyState(
        QString::fromUtf8(branding::kDisplayName),
        tr("Connect to PostgreSQL to browse its schema and run queries. "
           "Connection details are saved; the password goes to your system keyring."),
        this);
    m_tabsEmpty->setMark(icons::connectionPixmap(
        QStringLiteral("database"), ThemeManager::shared().palette().accent, 56));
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

    registerCommands();
    buildActions();

    // The keyboard reference is built from the registry, so it can never
    // advertise a binding the application does not actually have.
    for (const char* id : {"query.newConsole", "query.run", "view.commandPalette"}) {
        const app::Command* command = m_commands.find(QString::fromUtf8(id));
        if (command == nullptr || command->defaultShortcut.isEmpty()) {
            continue;
        }
        m_tabsEmpty->addHint(
            QKeySequence::fromString(command->defaultShortcut, QKeySequence::PortableText),
            command->title);
    }

    m_header = new HeaderBar(m_commands, this);

    auto* shell = new QWidget(this);
    auto* shellLayout = new QVBoxLayout(shell);
    shellLayout->setContentsMargins(0, 0, 0, 0);
    shellLayout->setSpacing(0);
    shellLayout->addWidget(m_header);
    shellLayout->addWidget(m_splitter, 1);
    setCentralWidget(shell);
    statusBar()->setSizeGripEnabled(true);

    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) {
        updateWindowTitle();
        updateHeader();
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
    // Whatever the user is pointing at: the sidebar selection first, then the
    // connection of the tab in front -- of either kind, so a browse tab counts.
    //
    // It used to fall straight to m_connections.front() whenever the front tab
    // was not a console, which opened every new console on whichever
    // connection happened to be first in the list, offline or not.
    app::Connection* connection = selectedConnection();
    if (connection == nullptr) {
        for (app::Connection* candidate : m_connections) {
            if (candidate->isOpen()) {
                connection = candidate;
                break;
            }
        }
    }
    if (connection == nullptr && !m_connections.empty()) {
        connection = m_connections.front();
    }
    addQueryTab(connection);
}

void MainWindow::registerCommands() {
    using app::Command;
    using app::CommandCategory;

    const auto hasConnection = [this] { return !m_connections.empty(); };
    // Any tab, not only a query console. Ctrl+W did nothing at all on a browse
    // tab, because this asked for the current *console* and a browse tab is
    // not one -- while closeCurrentTab() itself closes whatever is in front.
    const auto hasTab = [this] { return m_tabs->count() > 0; };

    m_commands.add(Command{.id = QStringLiteral("connection.new"),
                           .title = tr("New connection…"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = QStringLiteral("Ctrl+N"),
                           .alternateShortcuts = {},
                           .isEnabled = {},
                           .invoke = [this] { newConnection(); }});

    m_commands.add(Command{.id = QStringLiteral("connection.properties"),
                           .title = tr("Connection properties…"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = QStringLiteral("Alt+Return"),
                           .alternateShortcuts = {},
                           .isEnabled = [this] { return selectedConnection() != nullptr; },
                           .invoke = [this] { editSelectedConnection(); }});

    m_commands.add(Command{
        .id = QStringLiteral("connection.refresh"),
        .title = tr("Refresh schema"),
        .category = CommandCategory::Connection,
        .defaultShortcut = QStringLiteral("F5"),
        .alternateShortcuts = {},
        .isEnabled =
            [this] {
                const app::Connection* connection = selectedConnection();
                return connection != nullptr && connection->isOpen();
            },
        .invoke =
            [this] {
                // The tree loads lazily and never re-asks,
                // so a table created since a schema was
                // expanded is invisible until a restart.
                if (app::Connection* connection = selectedConnection()) {
                    m_schemaModel->refreshConnection(connection);
                    if (app::CompletionCatalog* catalog = m_catalogs.value(connection, nullptr);
                        catalog != nullptr) {
                        catalog->refresh();
                    }
                    statusBar()->showMessage(
                        tr("Reloading %1\u2026").arg(connection->config().name), 4000);
                }
            }});

    // Refresh reloads the schema of a connection that is up; this is for one
    // that is not. Without it a connection that dropped -- a laptop that slept,
    // a server that restarted -- could only be recovered by quitting, because
    // every other command on it is disabled while it is closed.
    m_commands.add(Command{.id = QStringLiteral("connection.reconnect"),
                           .title = tr("Reconnect"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = QStringLiteral("Shift+F5"),
                           .alternateShortcuts = {},
                           .isEnabled = [this] { return selectedConnection() != nullptr; },
                           .invoke = [this] { reconnectSelected(); }});

    m_commands.add(Command{.id = QStringLiteral("connection.databases"),
                           .title = tr("Open another database\u2026"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const app::Connection* connection = selectedConnection();
                                   return connection != nullptr && connection->isOpen();
                               },
                           .invoke = [this] { openMoreDatabases(); }});

    m_commands.add(Command{.id = QStringLiteral("connection.schemas"),
                           .title = tr("Schemas to show\u2026"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const app::Connection* connection = selectedConnection();
                                   return connection != nullptr && connection->isOpen();
                               },
                           .invoke = [this] { chooseSchemas(); }});

    m_commands.add(Command{.id = QStringLiteral("data.dump"),
                           .title = tr("Dump database\u2026"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+D"),
                           .alternateShortcuts = {},
                           .isEnabled = [this] { return selectedConnection() != nullptr; },
                           .invoke = [this] { dumpSelectedDatabase(); }});

    m_commands.add(Command{.id = QStringLiteral("data.restore"),
                           .title = tr("Restore a dump\u2026"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const app::Connection* connection = selectedConnection();
                                   return connection != nullptr && !connection->config().readOnly;
                               },
                           .invoke = [this] { restoreIntoSelectedDatabase(); }});

    m_commands.add(Command{.id = QStringLiteral("connection.remove"),
                           .title = tr("Remove connection…"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled = [this] { return selectedConnection() != nullptr; },
                           .invoke = [this] { removeSelectedConnection(); }});

    m_commands.add(Command{.id = QStringLiteral("connection.quit"),
                           .title = tr("Quit"),
                           .category = CommandCategory::Connection,
                           .defaultShortcut = QStringLiteral("Ctrl+Q"),
                           .alternateShortcuts = {},
                           .isEnabled = {},
                           .invoke = [this] { close(); }});

    // Ctrl+` is the console key every other developer tool uses; Ctrl+~ is the
    // same physical key with Shift, which is what people actually press when
    // they say "control tilde", and Ctrl+T is the habit from tabbed clients.
    // All three reach one command rather than three that drift apart.
    m_commands.add(
        Command{.id = QStringLiteral("query.newConsole"),
                .title = tr("New query console"),
                .category = CommandCategory::Query,
                .defaultShortcut = QStringLiteral("Ctrl+`"),
                .alternateShortcuts = {QStringLiteral("Ctrl+~"), QStringLiteral("Ctrl+T")},
                .isEnabled = hasConnection,
                .invoke = [this] { addTabForCurrentConnection(); }});

    m_commands.add(Command{.id = QStringLiteral("data.browse"),
                           .title = tr("Browse data"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+B"),
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   return !m_schemaModel
                                               ->relationForIndex(m_sidebar->currentIndex())
                                               .relation.isEmpty();
                               },
                           .invoke = [this] { browseSelectedRelation(); }});

    m_commands.add(Command{.id = QStringLiteral("data.export"),
                           .title = tr("Export result\u2026"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+E"),
                           .alternateShortcuts = {QStringLiteral("Ctrl+E")},
                           .isEnabled =
                               [this] {
                                   // Columns rather than rows: a statement
                                   // that legitimately returned nothing is
                                   // still a result worth writing out, and an
                                   // empty CSV with a header is the honest
                                   // record of it.
                                   const ResultTableModel* model = currentResultModel();
                                   return model != nullptr && model->columnCount() > 0;
                               },
                           .invoke = [this] { exportCurrentResult(); }});

    // F1 is the desktop convention and Ctrl+/ the editor one. "?" is what
    // anyone coming from vim will press, but it is not registered here: a
    // window-wide shortcut on a printable character makes that character
    // impossible to type in the SQL editor. It is bound to the sidebar alone,
    // where there is nothing to type -- which is also where LazyVim's "?"
    // lives.
    m_commands.add(Command{.id = QStringLiteral("view.shortcuts"),
                           .title = tr("Keys"),
                           .category = CommandCategory::View,
                           .defaultShortcut = QStringLiteral("F1"),
                           .alternateShortcuts = {QStringLiteral("Ctrl+/")},
                           .isEnabled = {},
                           .invoke = [this] { showShortcuts(); }});

    m_commands.add(Command{.id = QStringLiteral("view.filterSidebar"),
                           .title = tr("Find in connections"),
                           .category = CommandCategory::View,
                           .defaultShortcut = QStringLiteral("Ctrl+F"),
                           .alternateShortcuts = {},
                           .isEnabled = hasConnection,
                           .invoke = [this] { focusSidebarFilter(); }});

    m_commands.add(Command{.id = QStringLiteral("data.import"),
                           .title = tr("Import CSV\u2026"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+I"),
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const app::Connection* connection = selectedConnection();
                                   return connection != nullptr && connection->isOpen() &&
                                          !connection->config().readOnly &&
                                          !connection->isImporting() &&
                                          !targetRelation().relation.isEmpty();
                               },
                           .invoke = [this] { importIntoSelectedRelation(); }});

    m_commands.add(Command{.id = QStringLiteral("query.closeTab"),
                           .title = tr("Close tab"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+W"),
                           .alternateShortcuts = {},
                           .isEnabled = hasTab,
                           .invoke = [this] { closeCurrentTab(); }});

    // Run and Cancel are mutually exclusive on purpose: one tab has at most
    // one execution in flight, so exactly one of the two is live at any moment
    // and the shortcut cannot do the wrong one.
    // Without these, tabs are reachable only with the mouse: the editor
    // consumes Tab, so QTabWidget's own Ctrl+Tab never arrives.
    const auto hasSeveralTabs = [this] { return m_tabs->count() > 1; };

    m_commands.add(Command{.id = QStringLiteral("query.nextTab"),
                           .title = tr("Next tab"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+PgDown"),
                           .alternateShortcuts = {},
                           .isEnabled = hasSeveralTabs,
                           .invoke = [this] { nextTab(); }});

    m_commands.add(Command{.id = QStringLiteral("query.previousTab"),
                           .title = tr("Previous tab"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+PgUp"),
                           .alternateShortcuts = {},
                           .isEnabled = hasSeveralTabs,
                           .invoke = [this] { previousTab(); }});

    // Registered one per position rather than bound with a bare QShortcut, so
    // each one is in the palette and in the key reference like everything
    // else. Nine rows is the price of the rule that nothing is reachable by a
    // key the application cannot also tell you about.
    for (int position = 1; position <= 9; ++position) {
        m_commands.add(
            Command{.id = QStringLiteral("query.goToTab%1").arg(position),
                    .title = tr("Go to tab %1").arg(position),
                    .category = CommandCategory::Query,
                    .defaultShortcut = QStringLiteral("Alt+%1").arg(position),
                    .alternateShortcuts = {},
                    .isEnabled = [this, position] { return m_tabs->count() >= position; },
                    .invoke = [this, position] { m_tabs->setCurrentIndex(position - 1); }});
    }

    m_commands.add(Command{.id = QStringLiteral("query.run"),
                           .title = tr("Run statement"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Return"),
                           .alternateShortcuts = {QStringLiteral("Ctrl+R")},
                           .isEnabled =
                               [this] {
                                   const QueryTab* tab = currentTab();
                                   return tab != nullptr && tab->connection() != nullptr &&
                                          !tab->isRunning();
                               },
                           .invoke = [this] { runCurrentTab(); }});

    const auto canExplain = [this] {
        const QueryTab* tab = currentTab();
        return tab != nullptr && tab->connection() != nullptr && !tab->isRunning();
    };

    m_commands.add(Command{.id = QStringLiteral("query.explain"),
                           .title = tr("Explain statement"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+X"),
                           .alternateShortcuts = {},
                           .isEnabled = canExplain,
                           .invoke = [this] {
                               if (QueryTab* tab = currentTab()) {
                                   tab->explain(false);
                               }
                           }});

    // A separate command rather than a checkbox on the first: ANALYZE runs the
    // statement, and on a DELETE that is a DELETE. Two entries mean the
    // dangerous one is chosen deliberately and can never be the default.
    m_commands.add(Command{.id = QStringLiteral("query.explainAnalyze"),
                           .title = tr("Explain analyze — runs the statement"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Alt+X"),
                           .alternateShortcuts = {},
                           .isEnabled = canExplain,
                           .invoke = [this] {
                               if (QueryTab* tab = currentTab()) {
                                   tab->explain(true);
                               }
                           }});

    m_commands.add(Command{.id = QStringLiteral("query.cancel"),
                           .title = tr("Cancel"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Esc"),
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const QueryTab* tab = currentTab();
                                   return tab != nullptr && tab->isRunning();
                               },
                           .invoke = [this] { cancelCurrentTab(); }});

    // Enabled from the transaction's own state rather than from anything the
    // editor was asked to run: the only authority on whether a transaction is
    // open is the server, and it has already said so.
    const auto inTransaction = [this] {
        const QueryTab* tab = currentTab();
        return tab != nullptr && tab->connection() != nullptr &&
               db::isInTransaction(tab->connection()->transactionState());
    };

    m_commands.add(Command{.id = QStringLiteral("query.commit"),
                           .title = tr("Commit transaction"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+Return"),
                           .alternateShortcuts = {},
                           .isEnabled = inTransaction,
                           .invoke = [this] {
                               if (QueryTab* tab = currentTab();
                                   tab != nullptr && tab->connection() != nullptr) {
                                   static_cast<void>(tab->connection()->commit());
                               }
                           }});

    m_commands.add(Command{.id = QStringLiteral("query.rollback"),
                           .title = tr("Roll back transaction"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+Backspace"),
                           .alternateShortcuts = {},
                           .isEnabled = inTransaction,
                           .invoke = [this] {
                               if (QueryTab* tab = currentTab();
                                   tab != nullptr && tab->connection() != nullptr) {
                                   static_cast<void>(tab->connection()->rollback());
                               }
                           }});

    m_commands.add(Command{.id = QStringLiteral("view.settings"),
                           .title = tr("Preferences…"),
                           .category = CommandCategory::View,
                           .defaultShortcut = QStringLiteral("Ctrl+,"),
                           .alternateShortcuts = {},
                           .isEnabled = {},
                           .invoke = [this] { showSettings(); }});

    m_commands.add(Command{.id = QStringLiteral("view.commandPalette"),
                           .title = tr("Command palette"),
                           .category = CommandCategory::View,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+P"),
                           .alternateShortcuts = {},
                           .isEnabled = {},
                           .invoke = [this] { showCommandPalette(); }});
}

void MainWindow::buildActions() {
    // There is no menu bar. Every command still becomes a QAction owned by the
    // window, because that is what makes its shortcut live and what lets one
    // enablement rule govern the key, the palette row and the context menu at
    // once. What a menu bar used to provide -- discoverability -- the palette
    // and the header hint provide instead.
    for (const app::Command& command : m_commands.commands()) {
        auto* action = new QAction(command.title, this);
        addAction(action);
        QList<QKeySequence> shortcuts;
        if (!command.defaultShortcut.isEmpty()) {
            shortcuts.append(
                QKeySequence::fromString(command.defaultShortcut, QKeySequence::PortableText));
        }
        for (const QString& alternate : command.alternateShortcuts) {
            const QKeySequence sequence =
                QKeySequence::fromString(alternate, QKeySequence::PortableText);
            if (!sequence.isEmpty()) {
                shortcuts.append(sequence);
            }
        }
        // The menu shows the first; the rest still work. QAction::setShortcuts
        // is what makes one command answer to several keys without a second
        // registry entry that could drift out of step with this one.
        action->setShortcuts(shortcuts);
        action->setShortcutContext(Qt::WindowShortcut);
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
    for (QToolButton* button : m_sidebarButtons) {
        button->setEnabled(m_commands.isEnabled(button->property("commandId").toString()));
    }

    // Disabling the QAction disables its shortcut too, so a greyed menu entry
    // and a dead key are the same fact rather than two that can disagree.
    for (auto it = m_actions.cbegin(); it != m_actions.cend(); ++it) {
        it.value()->setEnabled(m_commands.isEnabled(it.key()));
    }
}

TableTab* MainWindow::addTableTab(app::Connection* connection,
                                  const QString& schema,
                                  const QString& relation,
                                  const std::optional<db::ColumnFilter>& filter) {
    if (connection == nullptr) {
        return nullptr;
    }

    auto* tab = new TableTab(connection, schema, relation, this);
    if (m_settings != nullptr) {
        tab->setPageSize(m_settings->browsePageSize());
    }
    if (filter.has_value()) {
        tab->addFilter(*filter);
    }

    // Following a key opens another browse tab, which can follow a key of its
    // own. The window opens tabs and a tab does not, so there is one place
    // that decides what a new tab looks like.
    connect(tab, &TableTab::exportRequested, this, [this, tab] {
        // The command reads the tab in front, so bring this one there first
        // rather than exporting whatever happened to be current.
        m_tabs->setCurrentWidget(tab);
        exportCurrentResult();
    });

    connect(tab,
            &TableTab::followRequested,
            this,
            [this, connection](const QString& targetSchema,
                               const QString& targetRelation,
                               const db::ColumnFilter& targetFilter) {
                addTableTab(connection, targetSchema, targetRelation, targetFilter);
            });

    const db::ConnectionConfig& config = connection->config();
    const int index = m_tabs->addTab(tab, QStringLiteral("%1.%2").arg(schema, relation));
    installCloseButton(index);
    m_tabs->tabBar()->setTabTextColor(index, Palette::environmentAccent(config.environment));
    m_tabs->setTabIcon(
        index, icons::connectionIcon(config.icon, Palette::environmentAccent(config.environment)));

    m_tabs->setCurrentIndex(index);
    updateEmptyState();
    updateWindowTitle();
    updateHeader();
    m_commands.contextChanged();
    return tab;
}

void MainWindow::browseSelectedRelation() {
    const SchemaTreeModel::RelationRef ref =
        m_schemaModel->relationForIndex(m_sidebar->currentIndex());
    if (ref.relation.isEmpty()) {
        return;
    }
    addTableTab(
        m_schemaModel->connectionForIndex(m_sidebar->currentIndex()), ref.schema, ref.relation);
}

void MainWindow::openMoreDatabases() {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr || !connection->isOpen()) {
        return;
    }

    DatabasePicker picker(*connection, this);
    if (picker.exec() != QDialog::Accepted) {
        return;
    }

    const db::ConnectionConfig source = connection->config();
    const QString password = passwordFor(source);

    for (const QString& database : picker.chosen()) {
        // A sibling connection to the same server, differing only in the
        // database. It inherits the environment, the read-only flag and the
        // icon, because those describe the server the user is talking to --
        // forgetting them here is how a production database ends up looking
        // like a development one.
        db::ConnectionConfig config = source;
        config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        config.database = database;
        config.name = QStringLiteral("%1 \u00b7 %2").arg(source.name, database);

        rememberPassword(config, password);

        if (m_workspaceUsable &&
            !m_workspace.saveConnection(config, static_cast<int>(m_connections.size()))) {
            statusBar()->showMessage(
                tr("%1 opened, but could not be saved: %2").arg(database, m_workspace.lastError()),
                12000);
        }
        addConnection(config, password);
    }
}

void MainWindow::removeSelectedConnection() {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr) {
        return;
    }

    const db::ConnectionConfig config = connection->config();

    // Asked first. This closes a live session, forgets the saved connection
    // and deletes its keyring entry -- three things the user cannot undo, and
    // one of them is not even in this application.
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(tr("Remove connection?"));
    box.setText(tr("Remove “%1”?").arg(config.name));
    box.setInformativeText(tr("Its tabs are closed, it stops appearing in the sidebar, and "
                              "its saved password is deleted from your keyring.\n\nThe "
                              "database itself is not touched."));
    QPushButton* remove = box.addButton(tr("Remove"), QMessageBox::DestructiveRole);
    box.addButton(tr("Cancel"), QMessageBox::RejectRole);
    box.setDefaultButton(qobject_cast<QPushButton*>(box.button(QMessageBox::Cancel)));
    box.exec();
    if (box.clickedButton() != remove) {
        return;
    }

    // Tabs first: they hold a pointer to the connection and would outlive it.
    for (int index = m_tabs->count() - 1; index >= 0; --index) {
        QWidget* widget = m_tabs->widget(index);
        const auto* queryTab = qobject_cast<QueryTab*>(widget);
        const auto* tableTab = qobject_cast<TableTab*>(widget);
        const bool belongsToIt = (queryTab != nullptr && queryTab->connection() == connection) ||
                                 (tableTab != nullptr && tableTab->connection() == connection);
        if (belongsToIt) {
            m_tabs->removeTab(index);
            delete widget;
        }
    }

    m_schemaModel->removeConnection(connection);
    std::erase(m_connections, connection);

    if (m_workspaceUsable && !m_workspace.removeConnection(config.id)) {
        QMessageBox::warning(this,
                             tr("Connection not removed"),
                             tr("It is gone from this session, but could not be removed from "
                                "the workspace: %1\n\nIt may come back on the next launch.")
                                 .arg(m_workspace.lastError()));
    }

    // The keyring entry goes too. Leaving a password behind for a connection
    // the user deleted is the opposite of what they asked for.
    app::SecretStore::shared().clear(config.id);

    connection->close();
    connection->deleteLater();

    updateEmptyState();
    updateWindowTitle();
    updateHeader();
    m_commands.contextChanged();
}

void MainWindow::showSettings() {
    if (m_settings == nullptr) {
        return;
    }
    SettingsDialog dialog(*m_settings, this);
    dialog.exec();
}

void MainWindow::applySettings() {
    if (m_settings == nullptr) {
        return;
    }
    switch (m_settings->themeSource()) {
    case app::ThemeSource::System:
        ThemeManager::shared().setThemeName({});
        ThemeManager::shared().setForcedPalette(std::nullopt);
        break;
    case app::ThemeSource::Dark:
        ThemeManager::shared().setThemeName({});
        ThemeManager::shared().setForcedPalette(true);
        break;
    case app::ThemeSource::Light:
        ThemeManager::shared().setThemeName({});
        ThemeManager::shared().setForcedPalette(false);
        break;
    case app::ThemeSource::Named:
        // Order matters: clearing the forced palette first means the named
        // theme is what gets read, not the built-in one it replaces.
        ThemeManager::shared().setForcedPalette(std::nullopt);
        ThemeManager::shared().setThemeName(m_settings->themeName());
        break;
    }
    ThemeManager::shared().setFontPointSizeOverride(m_settings->fontPointSize());

    for (int index = 0; index < m_tabs->count(); ++index) {
        if (auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(index))) {
            tab->setConfirmEveryWrite(m_settings->confirmEveryWrite());
        }
    }
}

void MainWindow::showCommandPalette() {
    if (m_palette == nullptr) {
        m_palette = new CommandPalette(m_commands, this);
    }
    m_palette->openPalette();
}

void MainWindow::nextTab() {
    if (m_tabs->count() < 2) {
        return;
    }
    // Wrapping on purpose: with two tabs, a shortcut that stops at the end is
    // a shortcut the user has to think about.
    m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count());
}

void MainWindow::previousTab() {
    if (m_tabs->count() < 2) {
        return;
    }
    const int count = m_tabs->count();
    m_tabs->setCurrentIndex(((m_tabs->currentIndex() - 1) + count) % count);
}

ResultTableModel* MainWindow::currentResultModel() const {
    QWidget* widget = m_tabs->currentWidget();
    if (auto* query = qobject_cast<QueryTab*>(widget)) {
        return query->resultModel();
    }
    if (auto* table = qobject_cast<TableTab*>(widget)) {
        return table->resultModel();
    }
    return nullptr;
}

void MainWindow::exportCurrentResult() {
    ResultTableModel* model = currentResultModel();
    if (model == nullptr || model->columnCount() == 0) {
        return;
    }

    ExportSubject subject;
    subject.rowsLoaded = model->rowCount();
    subject.complete = model->isFinished();
    subject.pendingEdits = model->pendingCount();
    subject.baseName = QStringLiteral("query-result");
    for (const db::ColumnMeta& column : model->columns()) {
        subject.columnNames.append(column.name);
    }

    // A browse tab knows which relation the rows came from, so it can offer
    // SQL INSERTs that name it, and it can read the whole thing again. A
    // console cannot: its rows may come from a join, and guessing a table
    // there would produce a file that inserts into the wrong place.
    auto* table = qobject_cast<TableTab*>(m_tabs->currentWidget());
    if (table != nullptr) {
        subject.qualifiedTable =
            app::Connection::quotedTableName(table->query().schema, table->query().relation);
        subject.baseName = table->query().relation;
        subject.totalRows = table->totalRows();
    }

    ExportDialog dialog(subject, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    const QString path = dialog.filePath();

    if (dialog.exportsWholeTable() && table != nullptr && table->connection() != nullptr) {
        exportWholeTable(*table, path, dialog.options());
        return;
    }
    const ExportOutcome outcome = exportResult(*model, path, dialog.options());
    if (!outcome.ok) {
        QMessageBox::warning(
            this, tr("Export failed"), tr("%1 was not written.\n\n%2").arg(path, outcome.error));
        return;
    }
    if (!outcome.warning.isEmpty()) {
        QMessageBox::warning(this, tr("Exported"), outcome.warning);
    }
    statusBar()->showMessage(
        tr("Wrote %n row(s) to %1", nullptr, static_cast<int>(outcome.rows)).arg(path), 6000);
}

db::TableQuery MainWindow::targetRelation() const {
    db::TableQuery target;
    if (auto* table = qobject_cast<TableTab*>(m_tabs->currentWidget())) {
        target.schema = table->query().schema;
        target.relation = table->query().relation;
        return target;
    }
    const SchemaTreeModel::RelationRef ref =
        m_schemaModel->relationForIndex(m_sidebar->currentIndex());
    target.schema = ref.schema;
    target.relation = ref.relation;
    return target;
}

void MainWindow::exportWholeTable(TableTab& tab,
                                  const QString& path,
                                  const db::ExportOptions& options) {
    app::Connection* connection = tab.connection();

    // The tab's own filters and sort, without its paging: what the user is
    // looking at, all of it. Re-running the page query with a huge LIMIT would
    // have the same effect and a worse failure mode on a table that grows
    // between the count and the read.
    db::TableQuery query = tab.query();
    query.offset = 0;
    query.limit = 0;

    const db::BoundStatement statement = app::Connection::selectAllStatement(query);
    const quint64 execution = connection->executeBound(statement.sql, statement.parameters);

    auto* streaming = new StreamingExport(*connection, execution, path, options, this);
    connect(streaming, &StreamingExport::progress, this, [this, path](quint64 rows) {
        statusBar()->showMessage(tr("Exporting to %1 — %L2 rows…").arg(path).arg(rows));
    });
    connect(streaming, &StreamingExport::finished, this, [this](quint64 rows, const QString& file) {
        statusBar()->showMessage(tr("Wrote %L1 rows to %2.").arg(rows).arg(file), 8000);
    });
    connect(streaming, &StreamingExport::failed, this, [this, path](const QString& message) {
        statusBar()->clearMessage();
        QMessageBox::warning(
            this, tr("Export failed"), tr("%1 was not written.\n\n%2").arg(path, message));
    });

    statusBar()->showMessage(tr("Exporting to %1…").arg(path));
}

void MainWindow::importIntoSelectedRelation() {
    app::Connection* connection = selectedConnection();
    const db::TableQuery target = targetRelation();
    if (connection == nullptr || !connection->isOpen() || target.relation.isEmpty()) {
        return;
    }

    ImportDialog dialog(*connection, target.schema, target.relation, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    std::shared_ptr<db::ImportSource> source = dialog.buildSource();
    if (source == nullptr) {
        QMessageBox::warning(
            this, tr("Import failed"), tr("%1 could not be opened.").arg(dialog.filePath()));
        return;
    }

    const db::ImportTarget importTarget = dialog.target();
    const QString label = QStringLiteral("%1.%2").arg(importTarget.schema, importTarget.relation);

    // Reported through the status bar rather than a modal progress box: the
    // import runs on the connection's own thread, and blocking the interface
    // to watch it would stop the user cancelling anything else.
    auto* progress = new QMetaObject::Connection;
    *progress =
        connect(connection, &app::Connection::importProgress, this, [this, label](qint64 rows) {
            statusBar()->showMessage(tr("Importing into %1 — %L2 rows…").arg(label).arg(rows));
        });

    const auto finish = [this, connection, progress] {
        disconnect(*progress);
        delete progress;
        m_commands.contextChanged();
        // The rows are in the table now, so anything showing that table is
        // out of date until it reads again.
        for (int index = 0; index < m_tabs->count(); ++index) {
            if (auto* table = qobject_cast<TableTab*>(m_tabs->widget(index));
                table != nullptr && table->connection() == connection) {
                table->refresh();
            }
        }
    };

    connect(
        connection,
        &app::Connection::importFinished,
        this,
        [this, label, finish](qint64 rows) {
            finish();
            statusBar()->showMessage(tr("Imported %L1 rows into %2.").arg(rows).arg(label), 8000);
        },
        Qt::SingleShotConnection);

    connect(
        connection,
        &app::Connection::importFailed,
        this,
        [this, finish](const core::Error& error) {
            finish();
            statusBar()->clearMessage();
            QMessageBox::warning(this,
                                 tr("Nothing was imported"),
                                 error.nextAction().isEmpty()
                                     ? error.message()
                                     : tr("%1\n\n%2").arg(error.message(), error.nextAction()));
        },
        Qt::SingleShotConnection);

    if (!connection->importRows(importTarget, std::move(source))) {
        finish();
    }
    m_commands.contextChanged();
}

void MainWindow::installCloseButton(int index) {
    if (index < 0 || index >= m_tabs->count()) {
        return;
    }
    auto* close = new QToolButton(m_tabs->tabBar());
    close->setObjectName(QStringLiteral("tabClose"));
    close->setText(QStringLiteral("\u00d7"));
    close->setToolTip(tr("Close tab  (Ctrl+W)"));
    close->setCursor(Qt::PointingHandCursor);
    close->setAutoRaise(true);
    close->setFocusPolicy(Qt::NoFocus);
    close->setFixedSize(16, 16);

    connect(close, &QToolButton::clicked, this, [this, close] {
        // Found by identity rather than by remembering the index: tabs move,
        // and a remembered index closes whichever tab drifted into it.
        for (int position = 0; position < m_tabs->count(); ++position) {
            if (m_tabs->tabBar()->tabButton(position, QTabBar::RightSide) == close) {
                QWidget* widget = m_tabs->widget(position);
                m_tabs->removeTab(position);
                widget->deleteLater();
                updateEmptyState();
                updateWindowTitle();
                m_commands.contextChanged();
                return;
            }
        }
    });

    m_tabs->tabBar()->setTabButton(index, QTabBar::RightSide, close);
}

void MainWindow::dumpSelectedDatabase() {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr) {
        return;
    }
    DumpDialog dialog(
        connection->config(), passwordFor(connection->config()), DumpDialog::Mode::Dump, this);
    static_cast<void>(dialog.exec());
}

void MainWindow::restoreIntoSelectedDatabase() {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr) {
        return;
    }

    // Restoring writes to every table in the database, so it asks once and
    // says which database -- the name is the thing people get wrong when two
    // connections differ only by it.
    if (QMessageBox::question(
            this,
            tr("Restore into %1?").arg(connection->config().database),
            tr("A restore writes over the objects in %1 on %2.\n\nThere is no undo.")
                .arg(connection->config().database, connection->config().displayTarget()),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No) != QMessageBox::Yes) {
        return;
    }

    DumpDialog dialog(
        connection->config(), passwordFor(connection->config()), DumpDialog::Mode::Restore, this);
    static_cast<void>(dialog.exec());
}

void MainWindow::showShortcuts() {
    ShortcutHelp help(m_commands, this);
    static_cast<void>(help.exec());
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

void MainWindow::wireConnection(app::Connection* connection) {
    // Read once the connection is up, and again whenever the schema is
    // refreshed -- the same moment a user would expect a table they just
    // created to start being offered.
    auto* catalog = new app::CompletionCatalog(*connection, this);
    m_catalogs.insert(connection, catalog);
    connect(connection, &app::Connection::opened, catalog, [catalog] { catalog->refresh(); });
    if (connection->isOpen()) {
        catalog->refresh();
    }

    // Commit and Roll back become available the moment the server says a
    // transaction is open, on every tab of this connection.
    connect(connection,
            &app::Connection::transactionStateChanged,
            this,
            [this](db::TransactionState) { m_commands.contextChanged(); });
}

app::Connection* MainWindow::selectedConnection() const {
    if (m_sidebar->isVisible()) {
        if (app::Connection* fromTree =
                m_schemaModel->connectionForIndex(m_sidebar->currentIndex());
            fromTree != nullptr) {
            return fromTree;
        }
    }
    return currentTabConnection();
}

QWidget* MainWindow::buildSidebarHeader() {
    // A titled panel rather than a bare tree. The label is the only thing
    // saying what the column is for before anything is in it, and the buttons
    // beside it are the two things done most often to a connection -- reaching
    // for a right-click menu to reload a schema is a step too many.
    m_sidebarTitle = new QLabel(tr("CONNECTIONS"), this);
    m_sidebarTitle->setObjectName(QStringLiteral("panelTitle"));

    const auto glyph = [](char32_t codePoint, const QString& fallback) {
        return Typography::shared().glyphOr(codePoint, fallback);
    };

    const auto addButton = [this](const QString& id, const QString& text) {
        auto* button = new QToolButton(this);
        button->setObjectName(QStringLiteral("panelButton"));
        button->setText(text);
        button->setAutoRaise(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setProperty("commandId", id);
        if (const app::Command* command = m_commands.find(id)) {
            const QString shortcut =
                QKeySequence::fromString(command->defaultShortcut, QKeySequence::PortableText)
                    .toString(QKeySequence::NativeText);
            button->setToolTip(shortcut.isEmpty()
                                   ? command->title
                                   : QStringLiteral("%1  (%2)").arg(command->title, shortcut));
        }
        connect(button, &QToolButton::clicked, this, [this, id] {
            static_cast<void>(m_commands.invoke(id));
        });
        m_sidebarButtons.append(button);
        return button;
    };

    auto* titleRow = new QWidget(this);
    titleRow->setObjectName(QStringLiteral("panelHeader"));
    auto* titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(0, 0, 4, 0);
    titleLayout->setSpacing(0);
    titleLayout->addWidget(m_sidebarTitle);
    titleLayout->addStretch(1);
    titleLayout->addWidget(
        addButton(QStringLiteral("view.filterSidebar"), glyph(U'\uf002', QStringLiteral("/"))));
    titleLayout->addWidget(addButton(QStringLiteral("connection.refresh"),
                                     glyph(U'\uf021', QStringLiteral("\u21bb"))));
    titleLayout->addWidget(
        addButton(QStringLiteral("connection.new"), glyph(U'\uf067', QStringLiteral("+"))));

    m_sidebarFilter = new QLineEdit(this);
    m_sidebarFilter->setObjectName(QStringLiteral("panelFilter"));
    m_sidebarFilter->setClearButtonEnabled(true);
    // Said plainly: the tree fetches a schema when it is expanded, so there is
    // nothing to search in a branch nobody has opened, and typing here must
    // not turn one keystroke into a hundred catalog queries.
    m_sidebarFilter->setPlaceholderText(tr("Filter what is loaded\u2026"));
    m_sidebarFilter->hide();

    connect(m_sidebarFilter, &QLineEdit::textChanged, this, [this](const QString& text) {
        applySidebarFilter(text);
    });

    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), m_sidebarFilter);
    escape->setContext(Qt::WidgetShortcut);
    connect(escape, &QShortcut::activated, this, [this] {
        m_sidebarFilter->clear();
        m_sidebarFilter->hide();
        m_sidebar->setFocus();
    });

    // Expanding a schema while a filter is on fetches rows that have never
    // been through it, and they would arrive visible in a tree showing only
    // matches.
    connect(m_schemaModel,
            &QAbstractItemModel::rowsInserted,
            this,
            [this](const QModelIndex&, int, int) {
                if (!m_sidebarFilter->text().trimmed().isEmpty()) {
                    applySidebarFilter(m_sidebarFilter->text());
                }
            });

    auto* header = new QWidget(this);
    auto* layout = new QVBoxLayout(header);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(titleRow);
    layout->addWidget(m_sidebarFilter);
    return header;
}

void MainWindow::focusSidebarFilter() {
    m_sidebarFilter->show();
    m_sidebarFilter->setFocus();
    m_sidebarFilter->selectAll();
}

void MainWindow::applySidebarFilter(const QString& query) {
    const QString trimmed = query.trimmed();
    const int rows = m_schemaModel->rowCount();
    for (int row = 0; row < rows; ++row) {
        static_cast<void>(filterSidebarNode(m_schemaModel->index(row, 0), trimmed, false));
    }
}

bool MainWindow::filterSidebarNode(const QModelIndex& index,
                                   const QString& query,
                                   bool ancestorMatched) {
    const QString name = m_schemaModel->data(index, Qt::DisplayRole).toString();
    const bool selfMatches = query.isEmpty() || core::fuzzyMatch(query, name).has_value();
    // A node that matched shows everything under it: having found "orders",
    // hiding its columns would answer the search with an empty branch.
    const bool showEverything = ancestorMatched || selfMatches;

    bool descendantMatched = false;
    const int rows = m_schemaModel->rowCount(index);
    for (int row = 0; row < rows; ++row) {
        if (filterSidebarNode(m_schemaModel->index(row, 0, index), query, showEverything)) {
            descendantMatched = true;
        }
    }

    m_sidebar->setRowHidden(index.row(), index.parent(), !(showEverything || descendantMatched));
    if (!query.isEmpty() && descendantMatched && !selfMatches) {
        // Opened so the match is on screen. A filter that leaves the answer
        // inside a collapsed branch has not found anything the user can see.
        m_sidebar->expand(index);
    }
    return showEverything || descendantMatched;
}

void MainWindow::chooseSchemas() {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr || !connection->isOpen()) {
        return;
    }

    SchemaPicker picker(*connection, this);
    if (picker.exec() != QDialog::Accepted) {
        return;
    }

    db::ConnectionConfig config = connection->config();
    const QStringList chosen = picker.chosen();
    const bool showSystem = picker.showSystemSchemas();
    if (config.visibleSchemas == chosen && config.showSystemSchemas == showSystem) {
        return;
    }

    config.visibleSchemas = chosen;
    config.showSystemSchemas = showSystem;
    connection->applyConfig(config);

    // The tree was built from the old choice, so it has to be read again. No
    // reconnect: which schemas are listed is a question about the sidebar, not
    // about the session.
    m_schemaModel->refreshConnection(connection);

    if (m_workspaceUsable) {
        int order = 0;
        for (const app::Connection* existing : m_connections) {
            if (existing == connection) {
                break;
            }
            ++order;
        }
        if (!m_workspace.saveConnection(connection->config(), order)) {
            QMessageBox::warning(this,
                                 tr("Choice not saved"),
                                 tr("The sidebar was updated for this session, but the choice "
                                    "could not be written to the workspace: %1")
                                     .arg(m_workspace.lastError()));
        }
    }
}

void MainWindow::showSidebarMenu(const QPoint& position) {
    const QModelIndex index = m_sidebar->indexAt(position);
    if (index.isValid()) {
        // Right-clicking acts on what was clicked, not on whatever happened to
        // be selected before.
        m_sidebar->setCurrentIndex(index);
        m_commands.contextChanged();
    }

    QMenu menu(this);
    const auto addCommand = [this, &menu](const QString& id, QMenu* target = nullptr) {
        const app::Command* command = m_commands.find(id);
        if (command == nullptr) {
            return;
        }
        QAction* action = (target == nullptr ? menu : *target).addAction(command->title);
        action->setEnabled(m_commands.isEnabled(id));
        connect(action, &QAction::triggered, this, [this, id] {
            static_cast<void>(m_commands.invoke(id));
        });
    };

    // A relation node gets its own first entry; everything else is about the
    // connection the node belongs to.
    const QString preview = m_schemaModel->previewStatementFor(index);
    if (!preview.isEmpty()) {
        addCommand(QStringLiteral("data.browse"));
        addCommand(QStringLiteral("data.import"));
        addCommand(QStringLiteral("data.export"));
        QAction* action = menu.addAction(tr("Open in a query console"));
        app::Connection* connection = m_schemaModel->connectionForIndex(index);
        action->setEnabled(connection != nullptr);
        connect(action, &QAction::triggered, this, [this, connection, preview] {
            addQueryTab(connection, preview);
        });
        menu.addSeparator();
    }

    addCommand(QStringLiteral("query.newConsole"));

    // On a table, the connection's own actions go behind one entry. Fifteen
    // items in a flat list, most of them about the server rather than the
    // table that was clicked, is a menu people stop reading.
    const auto connectionCommands = [&addCommand](QMenu& target) {
        addCommand(QStringLiteral("connection.refresh"), &target);
        addCommand(QStringLiteral("connection.reconnect"), &target);
        target.addSeparator();
        addCommand(QStringLiteral("connection.databases"), &target);
        addCommand(QStringLiteral("connection.schemas"), &target);
        target.addSeparator();
        addCommand(QStringLiteral("data.dump"), &target);
        addCommand(QStringLiteral("data.restore"), &target);
        target.addSeparator();
        addCommand(QStringLiteral("connection.properties"), &target);
        addCommand(QStringLiteral("connection.remove"), &target);
    };

    menu.addSeparator();
    if (preview.isEmpty()) {
        connectionCommands(menu);
    } else {
        QMenu* submenu = menu.addMenu(tr("Connection"));
        connectionCommands(*submenu);
    }

    menu.exec(m_sidebar->viewport()->mapToGlobal(position));
}

void MainWindow::editSelectedConnection() {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr) {
        return;
    }

    const db::ConnectionConfig before = connection->config();

    ConnectionDialog dialog(this);
    dialog.setConfig(before);
    // The password is in the keyring, not here. An empty field means "leave it
    // alone"; the placeholder says so rather than looking like a lost password.
    dialog.setPasswordPlaceholder(tr("unchanged — stored in the keyring"));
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

    const db::ConnectionConfig after = dialog.config();
    const QString validationError = after.validationError();
    if (!validationError.isEmpty()) {
        QMessageBox::warning(this, tr("Incomplete connection"), validationError);
        return;
    }

    connection->applyConfig(after);
    refreshConnectionPresentation(connection);
    updateHeader();

    if (m_workspaceUsable) {
        int order = 0;
        for (const app::Connection* existing : m_connections) {
            if (existing == connection) {
                break;
            }
            ++order;
        }
        if (!m_workspace.saveConnection(connection->config(), order)) {
            QMessageBox::warning(this,
                                 tr("Changes not saved"),
                                 tr("The connection was updated for this session, but could "
                                    "not be written to the workspace: %1")
                                     .arg(m_workspace.lastError()));
        }
    }

    rememberPassword(connection->config(), dialog.password());

    if (!db::requiresReconnect(before, after)) {
        return;
    }

    // Saving a new host, database or user and then watching nothing happen is
    // not a saved connection, it is a lie about one. The session has to be
    // reopened for the new settings to mean anything, so it is -- except when
    // that would throw away a running query, which is the user's call.
    bool busy = false;
    for (int index = 0; index < m_tabs->count(); ++index) {
        auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(index));
        if (tab != nullptr && tab->connection() == connection && tab->isRunning()) {
            busy = true;
            break;
        }
    }

    if (busy && QMessageBox::question(
                    this,
                    tr("Reconnect now?"),
                    tr("The new settings only apply to a new session, and this connection is "
                       "running a statement.\n\nReconnecting cancels it."),
                    QMessageBox::Yes | QMessageBox::No,
                    QMessageBox::No) != QMessageBox::Yes) {
        return;
    }

    reconnect(connection);
}

void MainWindow::refreshConnectionPresentation(const app::Connection* connection) {
    for (int index = 0; index < m_tabs->count(); ++index) {
        auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(index));
        if (tab == nullptr || tab->connection() != connection) {
            continue;
        }
        const db::ConnectionConfig& config = connection->config();
        m_tabs->setTabText(index, tabLabelFor(connection));
        m_tabs->tabBar()->setTabTextColor(index, Palette::environmentAccent(config.environment));
        m_tabs->setTabIcon(
            index,
            icons::connectionIcon(config.icon, Palette::environmentAccent(config.environment)));
    }
    updateWindowTitle();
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
    if (m_header != nullptr) {
        m_header->applyTheme();
    }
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

QString MainWindow::tabLabelFor(const app::Connection* connection) const {
    // Numbered per connection: two consoles both labelled "local dev" are two
    // tabs the user cannot tell apart, which is the one thing a tab label has
    // to do. Unconnected consoles are numbered for the same reason. Counting
    // existing tabs rather than keeping a counter means the numbers stay small
    // after tabs are closed.
    int existing = 0;
    for (int index = 0; index < m_tabs->count(); ++index) {
        const auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(index));
        if (tab != nullptr && tab->connection() == connection) {
            ++existing;
        }
    }

    const QString base = connection != nullptr ? connection->config().name : tr("No connection");
    return QStringLiteral("%1 %2").arg(base).arg(existing + 1);
}

app::Connection* MainWindow::currentTabConnection() const {
    // Any tab, not just a query console. The header read currentTab(), which
    // is a QueryTab*, so a browse tab in front reported "No connection" while
    // plainly showing that connection's rows.
    QWidget* widget = m_tabs->currentWidget();
    if (auto* query = qobject_cast<QueryTab*>(widget)) {
        return query->connection();
    }
    if (auto* table = qobject_cast<TableTab*>(widget)) {
        return table->connection();
    }
    return nullptr;
}

void MainWindow::updateHeader() {
    const app::Connection* connection = currentTabConnection();
    m_header->setConnection(connection != nullptr ? &connection->config() : nullptr);
}

void MainWindow::updateWindowTitle() {
    const QString base = QString::fromUtf8(branding::kDisplayName);

    const app::Connection* connection = currentTabConnection();
    if (connection == nullptr) {
        setWindowTitle(base);
        return;
    }

    const db::ConnectionConfig& config = connection->config();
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
    wireConnection(connection);
    connection->open(password);
    updateEmptyState();
    m_commands.contextChanged();
    return connection;
}

QString MainWindow::passwordFor(const db::ConnectionConfig& config) {
    // Only the in-memory copy. The keyring is read asynchronously elsewhere,
    // and blocking on it here would freeze the interface on a locked keyring.
    // An empty answer is fine: the new connection then prompts or relies on
    // .pgpass, exactly as a fresh one would.
    return app::SessionPasswords::shared().recall(config.id);
}

void MainWindow::rememberPassword(const db::ConnectionConfig& config, const QString& password) {
    // An empty password is not stored at all: there would be nothing to
    // remember, and an empty keyring entry would mask a .pgpass entry that
    // does work.
    if (password.isEmpty()) {
        return;
    }

    switch (config.passwordPolicy) {
    case db::PasswordPolicy::Forever:
        app::SecretStore::shared().store(
            config.id,
            QCoreApplication::translate("bazashi::ui::MainWindow", "%1 (%2)")
                .arg(config.name, config.displayTarget()),
            password);
        return;
    case db::PasswordPolicy::UntilRestart:
        // Memory only. Anything already in the keyring for this connection is
        // removed, because the user has just said not to keep it there.
        app::SessionPasswords::shared().remember(config.id, password);
        app::SecretStore::shared().clear(config.id);
        return;
    case db::PasswordPolicy::Never:
        app::SessionPasswords::shared().forget(config.id);
        app::SecretStore::shared().clear(config.id);
        return;
    }
}

QString MainWindow::askForPassword(const db::ConnectionConfig& config) {
    // The prompt for a connection that keeps nothing. Modal on purpose: there
    // is nothing to show until it is answered.
    QInputDialog prompt(this);
    prompt.setWindowTitle(tr("Password"));
    prompt.setLabelText(tr("Password for %1").arg(config.displayTarget()));
    prompt.setTextEchoMode(QLineEdit::NoEcho);
    prompt.setInputMode(QInputDialog::TextInput);
    if (prompt.exec() != QDialog::Accepted) {
        return {};
    }
    return prompt.textValue();
}

app::Connection* MainWindow::addSavedConnection(const db::ConnectionConfig& config) {
    auto* connection = new app::Connection(config);
    m_connections.push_back(connection);
    m_schemaModel->addConnection(connection);
    wireConnection(connection);

    connect(connection, &app::Connection::openFailed, this, [this](const core::Error& error) {
        statusBar()->showMessage(tr("%1 — %2").arg(error.message(), error.nextAction()), 12000);
    });

    openWithStoredPassword(connection);
    updateEmptyState();
    m_commands.contextChanged();
    return connection;
}

void MainWindow::openWithStoredPassword(app::Connection* connection) {
    const db::ConnectionConfig& config = connection->config();

    if (config.passwordPolicy != db::PasswordPolicy::Forever) {
        // Nothing to fetch: it is either in memory for this run, or the user
        // asked to be prompted. Either way the keyring is not involved.
        const QString remembered = app::SessionPasswords::shared().recall(config.id);
        connection->open(remembered.isEmpty() ? askForPassword(config) : remembered);
        return;
    }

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
}

void MainWindow::reconnectSelected() {
    reconnect(selectedConnection());
}

void MainWindow::reconnect(app::Connection* connection) {
    if (connection == nullptr) {
        return;
    }

    // The tree is emptied before the sessions go, not after: its nodes are
    // filled by replies from the very sessions being torn down, and a reply
    // arriving into a half-cleared tree is how a refresh crashes.
    m_schemaModel->refreshConnection(connection);

    if (connection->isOpen()) {
        connection->close();
    }
    statusBar()->showMessage(tr("Reconnecting to %1\u2026").arg(connection->config().name), 6000);

    openWithStoredPassword(connection);
    refreshConnectionPresentation(connection);
    m_commands.contextChanged();
}

QueryTab* MainWindow::addQueryTab(app::Connection* connection, const QString& sql) {
    auto* tab = new QueryTab(connection, this);
    if (!sql.isEmpty()) {
        tab->setText(sql);
    }

    const int index = m_tabs->addTab(tab, tabLabelFor(connection));
    installCloseButton(index);

    if (connection != nullptr) {
        // The environment colour and the chosen icon are on the tab itself, so
        // both are visible before the user types rather than after they press
        // Run.
        const db::ConnectionConfig& config = connection->config();
        m_tabs->tabBar()->setTabTextColor(index, Palette::environmentAccent(config.environment));
        m_tabs->setTabIcon(
            index,
            icons::connectionIcon(config.icon, Palette::environmentAccent(config.environment)));
    }

    if (m_settings != nullptr) {
        tab->setConfirmEveryWrite(m_settings->confirmEveryWrite());
    }
    if (app::CompletionCatalog* catalog = m_catalogs.value(connection, nullptr);
        catalog != nullptr) {
        tab->setCompletionCatalog(*catalog);
    }

    // While a statement runs, Run must be unavailable and Cancel available.
    // Deriving both from one signal is what stops them from disagreeing.
    connect(tab, &QueryTab::runningChanged, this, [this](bool) { m_commands.contextChanged(); });

    connect(tab, &QueryTab::exportRequested, this, [this, tab] {
        m_tabs->setCurrentWidget(tab);
        exportCurrentResult();
    });

    m_tabs->setCurrentIndex(index);
    tab->editor()->setFocus();
    updateEmptyState();
    updateWindowTitle();
    updateHeader();
    m_commands.contextChanged();
    return tab;
}

QueryTab* MainWindow::currentTab() const {
    return qobject_cast<QueryTab*>(m_tabs->currentWidget());
}

QueryTab* MainWindow::tabAt(int index) const {
    return qobject_cast<QueryTab*>(m_tabs->widget(index));
}

QWidget* MainWindow::tabAtIndex(int index) const {
    return m_tabs->widget(index);
}

void MainWindow::setCurrentTab(QueryTab* tab) {
    const int index = m_tabs->indexOf(tab);
    if (index >= 0) {
        m_tabs->setCurrentIndex(index);
    }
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

    rememberPassword(config, dialog.password());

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

    if (!result.confidentialityWarning.isEmpty()) {
        // Said out loud rather than left in a log nobody reads: the user is
        // entitled to know their connection details are readable by other
        // accounts on this machine.
        statusBar()->showMessage(result.confidentialityWarning, 20000);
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

    // Built once the workspace is usable, because that is where preferences
    // live. Everything before this point runs on the defaults.
    m_settings = std::make_unique<app::Settings>(m_workspace);
    connect(m_settings.get(), &app::Settings::changed, this, &MainWindow::applySettings);
    applySettings();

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
    const QList<app::TabState> savedTabs =
        m_settings->restoreTabs() ? m_workspace.tabs() : QList<app::TabState>{};
    for (const app::TabState& tab : savedTabs) {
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
    // An open transaction is rolled back when the connection drops, so quitting
    // silently would discard work the user believes is pending. Asked, not
    // assumed -- and the wording says what quitting will do, not what it might.
    QStringList uncommitted;
    for (const app::Connection* connection : m_connections) {
        if (db::isInTransaction(connection->transactionState())) {
            uncommitted.append(connection->config().name);
        }
    }
    if (!uncommitted.isEmpty()) {
        const auto answer = QMessageBox::question(
            this,
            tr("Uncommitted transaction"),
            tr("%n connection(s) have an open transaction: %1.\n\nQuitting rolls them "
               "back and loses the changes they contain. Quit anyway?",
               nullptr,
               static_cast<int>(uncommitted.size()))
                .arg(uncommitted.join(QStringLiteral(", "))),
            QMessageBox::Cancel | QMessageBox::Discard,
            QMessageBox::Cancel);
        if (answer != QMessageBox::Discard) {
            event->ignore();
            return;
        }
    }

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
