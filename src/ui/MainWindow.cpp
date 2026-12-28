// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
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
#include "app/SqlFile.h"
#include "bazashi/branding.h"
#include "core/Fuzzy.h"
#include "ui/ClipboardCommands.h"
#include "ui/CommandPalette.h"
#include "ui/ConnectionDialog.h"
#include "ui/ConnectionIcons.h"
#include "ui/ConnectionManager.h"
#include "ui/DataActions.h"
#include "ui/DatabasePicker.h"
#include "ui/DialogRunner.h"
#include "ui/DumpDialog.h"
#include "ui/EmptyState.h"
#include "ui/ExportDialog.h"
#include "ui/ExportRunner.h"
#include "ui/HeaderBar.h"
#include "ui/HistoryDialog.h"
#include "ui/ImportDialog.h"
#include "ui/PlainText.h"
#include "ui/QueryTab.h"
#include "ui/ResultTableModel.h"
#include "ui/SchemaPicker.h"
#include "ui/SchemaTreeDelegate.h"
#include "ui/SchemaTreeModel.h"
#include "ui/ScriptTab.h"
#include "ui/SettingsDialog.h"
#include "ui/ShortcutHelp.h"
#include "ui/Sidebar.h"
#include "ui/SqlEditor.h"
#include "ui/StructureDialog.h"
#include "ui/TableTab.h"
#include "ui/Theme.h"

namespace bazashi::ui {

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    setWindowTitle(QString::fromUtf8(branding::kDisplayName));
    resize(1360, 860);

    m_sidebar = new Sidebar(m_commands, this);
    m_schemaModel = m_sidebar->model();

    connect(
        m_sidebar, &Sidebar::selectionChanged, &m_commands, &app::CommandRegistry::contextChanged);
    connect(m_sidebar, &Sidebar::menuRequested, this, &MainWindow::showSidebarMenu);
    connect(m_sidebar, &Sidebar::helpRequested, this, &MainWindow::showShortcuts);
    connect(
        m_sidebar, &Sidebar::loadFailed, this, [this](const QString& node, const QString& message) {
            statusBar()->showMessage(tr("Could not read %1: %2").arg(node, message), 8000);
        });
    connect(m_sidebar,
            &Sidebar::browseRequested,
            this,
            [this](app::Connection* connection, const QString& schema, const QString& relation) {
                addTableTab(connection, schema, relation);
            });
    connect(
        m_sidebar,
        &Sidebar::consoleRequested,
        this,
        [this](app::Connection* connection, const QString& sql) { addQueryTab(connection, sql); });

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

    m_data = new DataActions(*m_tabs, *statusBar(), *this);
    connect(m_data, &DataActions::relationsChanged, this, [this](app::Connection* connection) {
        // The rows are in the table now, so anything showing that table is out
        // of date until it reads again.
        for (int index = 0; index < m_tabs->count(); ++index) {
            if (auto* table = qobject_cast<TableTab*>(m_tabs->widget(index));
                table != nullptr && table->connection() == connection) {
                table->refresh();
            }
        }
        m_commands.contextChanged();
    });

    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this](int index) {
        static_cast<void>(closeTabAt(index));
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
    m_splitter->addWidget(m_sidebar);
    m_splitter->addWidget(m_tabsStack);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({260, 1100});
    m_splitter->setChildrenCollapsible(false);

    // Before registerCommands(): command enablement asks how many connections
    // there are while the registry is being filled, and a null manager there
    // is the whole of the last extraction's crash.
    m_connections = new ConnectionManager(m_workspace, *this);
    connect(m_connections,
            &ConnectionManager::added,
            this,
            [this](app::Connection* connection, bool userInitiated) {
                m_schemaModel->addConnection(connection);
                wireConnection(connection);

                if (userInitiated) {
                    connect(connection,
                            &app::Connection::openFailed,
                            this,
                            [this](const core::Error& error) {
                                QMessageBox box(this);
                                box.setIcon(QMessageBox::Warning);
                                box.setWindowTitle(tr("Could not connect"));
                                // Plain text because the detail below is the
                                // server's own words, and a rogue server that
                                // can put markup on screen can make this
                                // client fetch a URL it chose.
                                box.setTextFormat(Qt::PlainText);
                                box.setText(error.message());
                                // The next action is part of the error, not an
                                // afterthought: an error that does not say what
                                // to do is half an error.
                                box.setInformativeText(error.nextAction());
                                // And libpq's own sentence behind "Show
                                // Details", because the diagnosis above is our
                                // reading of it and a bug report needs the
                                // original.
                                box.setDetailedText(error.detail());
                                box.exec();
                            });
                } else {
                    // Restored at startup. A modal box in front of an interface
                    // the user has not looked at yet is not a good greeting.
                    connect(connection,
                            &app::Connection::openFailed,
                            this,
                            [this](const core::Error& error) {
                                statusBar()->showMessage(
                                    tr("%1 — %2").arg(error.message(), error.nextAction()), 12000);
                            });
                }

                updateEmptyState();
                m_commands.contextChanged();
            });

    connect(m_connections, &ConnectionManager::removing, this, [this](app::Connection* connection) {
        // Tabs first: they hold a pointer to the connection and would
        // outlive it.
        for (int index = m_tabs->count() - 1; index >= 0; --index) {
            QWidget* widget = m_tabs->widget(index);
            const auto* queryTab = qobject_cast<QueryTab*>(widget);
            const auto* tableTab = qobject_cast<TableTab*>(widget);
            const auto* scriptTab = qobject_cast<ScriptTab*>(widget);
            const bool belongsToIt =
                (queryTab != nullptr && queryTab->connection() == connection) ||
                (tableTab != nullptr && tableTab->connection() == connection) ||
                (scriptTab != nullptr && scriptTab->connection() == connection);
            if (belongsToIt) {
                m_tabs->removeTab(index);
                delete widget;
            }
        }

        m_schemaModel->removeConnection(connection);

        // The catalog was keyed by the connection pointer. Left behind,
        // its key dangles and the next connection allocated at the same
        // address inherits somebody else's table names.
        if (app::CompletionCatalog* catalog = m_catalogs.take(connection); catalog != nullptr) {
            catalog->deleteLater();
        }
    });

    connect(m_connections, &ConnectionManager::message, this, [this](const QString& text) {
        statusBar()->showMessage(text, 12000);
    });

    m_clipboard = new ClipboardCommands(m_commands, this);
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
    // widgets that reference them. Deleted here rather than left to QObject:
    // the manager is a child like every widget is, and the destruction order
    // among siblings is not the one this needs.
    delete m_connections;
    m_connections = nullptr;
}

app::Connection* MainWindow::connectionForNewTab() const {
    // Whatever the user is pointing at: the sidebar selection first, then the
    // connection of the tab in front -- of either kind, so a browse tab counts.
    //
    // It used to fall straight to m_connections.front() whenever the front tab
    // was not a console, which opened every new console on whichever
    // connection happened to be first in the list, offline or not.
    app::Connection* connection = selectedConnection();
    if (connection == nullptr) {
        for (app::Connection* candidate : m_connections->all()) {
            if (candidate->isOpen()) {
                connection = candidate;
                break;
            }
        }
    }
    if (connection == nullptr && !m_connections->empty()) {
        connection = m_connections->all().front();
    }
    return connection;
}

void MainWindow::addTabForCurrentConnection() {
    addQueryTab(connectionForNewTab());
}

void MainWindow::registerCommands() {
    using app::Command;
    using app::CommandCategory;

    const auto hasConnection = [this] { return !m_connections->empty(); };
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
                           .invoke =
                               [this] {
                                   if (app::Connection* connection = selectedConnection()) {
                                       m_data->dump(*connection);
                                   }
                               }});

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
                           .invoke =
                               [this] {
                                   if (app::Connection* connection = selectedConnection()) {
                                       m_data->restore(*connection);
                                   }
                               }});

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
                                               ->relationForIndex(m_sidebar->view()->currentIndex())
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
                                   const ResultTableModel* model = m_data->currentResultModel();
                                   return model != nullptr && model->columnCount() > 0;
                               },
                           .invoke = [this] { m_data->exportResult(); }});

    // The results of a SQL file's run, every one at once. A console holds one
    // result, so there is nothing for this to do there.
    m_commands.add(Command{.id = QStringLiteral("data.exportAll"),
                           .title = tr("Export all results\u2026"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Alt+E"),
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const auto* script =
                                       qobject_cast<ScriptTab*>(m_tabs->currentWidget());
                                   if (script != nullptr) {
                                       return script->resultCount() > 0;
                                   }
                                   // A console's run of several statements,
                                   // once it has finished.
                                   const QueryTab* query = currentTab();
                                   return query != nullptr && !query->isRunning() &&
                                          !query->batchResults().isEmpty();
                               },
                           .invoke = [this] { m_data->exportAllResults(); }});

    // F1 is the desktop convention and Ctrl+/ the editor one. "?" is what
    // anyone coming from vim will press, but it is not registered here: a
    // window-wide shortcut on a printable character makes that character
    // impossible to type in the SQL editor. It is bound to the sidebar alone,
    // where there is nothing to type -- which is also where LazyVim's "?"
    // lives.
    m_commands.add(Command{.id = QStringLiteral("view.history"),
                           .title = tr("History\u2026"),
                           .category = CommandCategory::View,
                           .defaultShortcut = QStringLiteral("Ctrl+H"),
                           .alternateShortcuts = {},
                           .isEnabled = [this] { return m_workspaceUsable; },
                           .invoke = [this] { showHistory(); }});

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
                           .invoke = [this] { m_sidebar->focusFilter(); }});

    m_commands.add(Command{.id = QStringLiteral("data.structure"),
                           .title = tr("Table structure\u2026"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+I"),
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const app::Connection* connection = selectedConnection();
                                   return connection != nullptr && connection->isOpen() &&
                                          !selectedRelation().relation.isEmpty();
                               },
                           .invoke =
                               [this] {
                                   if (app::Connection* connection = selectedConnection()) {
                                       m_data->showStructure(*connection, selectedRelation());
                                   }
                               }});

    // Next to the structure view, which has the same button. As a command of
    // its own because copying a script should not cost opening a dialog.
    m_commands.add(Command{.id = QStringLiteral("data.copyDdl"),
                           .title = tr("Copy DDL"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const app::Connection* connection = selectedConnection();
                                   return connection != nullptr && connection->isOpen() &&
                                          !selectedRelation().relation.isEmpty();
                               },
                           .invoke =
                               [this] {
                                   if (app::Connection* connection = selectedConnection()) {
                                       m_data->copyDdl(*connection, selectedRelation());
                                   }
                               }});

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
                                          !selectedRelation().relation.isEmpty();
                               },
                           .invoke =
                               [this] {
                                   if (app::Connection* connection = selectedConnection()) {
                                       m_data->importInto(*connection, selectedRelation());
                                   }
                               }});

    m_commands.add(Command{.id = QStringLiteral("data.runFile"),
                           .title = tr("Run SQL file\u2026"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const app::Connection* connection = selectedConnection();
                                   return connection != nullptr && connection->isOpen();
                               },
                           .invoke = [this] { runSqlFile(); }});

    m_commands.add(Command{.id = QStringLiteral("file.open"),
                           .title = tr("Open SQL file\u2026"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+O"),
                           .alternateShortcuts = {},
                           .isEnabled = {},
                           .invoke = [this] { static_cast<void>(openSqlFile()); }});

    const auto hasConsole = [this] { return currentTab() != nullptr; };
    m_commands.add(Command{.id = QStringLiteral("file.save"),
                           .title = tr("Save SQL file"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+S"),
                           .alternateShortcuts = {},
                           .isEnabled = hasConsole,
                           .invoke = [this] {
                               if (QueryTab* tab = currentTab()) {
                                   static_cast<void>(saveTab(tab, false));
                               }
                           }});

    m_commands.add(Command{.id = QStringLiteral("file.saveAs"),
                           .title = tr("Save SQL file as\u2026"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Shift+S"),
                           .alternateShortcuts = {},
                           .isEnabled = hasConsole,
                           .invoke = [this] {
                               if (QueryTab* tab = currentTab()) {
                                   static_cast<void>(saveTab(tab, true));
                               }
                           }});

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

    m_commands.add(Command{.id = QStringLiteral("query.runAll"),
                           .title = tr("Run all statements"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Alt+Return"),
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const QueryTab* tab = currentTab();
                                   return tab != nullptr && tab->connection() != nullptr &&
                                          !tab->isRunning();
                               },
                           .invoke =
                               [this] {
                                   if (QueryTab* tab = currentTab()) {
                                       tab->runAll();
                                   }
                               }});

    const auto canExplain = [this] {
        const QueryTab* tab = currentTab();
        return tab != nullptr && tab->connection() != nullptr && !tab->isRunning();
    };

    m_commands.add(Command{.id = QStringLiteral("query.format"),
                           .title = tr("Format statement"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = QStringLiteral("Ctrl+Alt+L"),
                           .alternateShortcuts = {},
                           .isEnabled = [this] { return currentTab() != nullptr; },
                           .invoke =
                               [this] {
                                   if (QueryTab* tab = currentTab()) {
                                       tab->formatStatement();
                                   }
                               }});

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
                                   const auto* script =
                                       qobject_cast<ScriptTab*>(m_tabs->currentWidget());
                                   return (tab != nullptr && tab->isRunning()) ||
                                          (script != nullptr && script->isRunning());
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
    m_sidebar->refreshCommandStates();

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
    m_clipboard->bind(tab->resultGrid(), app::Connection::quotedTableName(schema, relation));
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
        m_data->exportResult();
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
    m_tabs->setTabToolTip(
        index,
        QStringLiteral("%1.%2\n%3\n%4")
            .arg(
                schema, relation, connection->config().name, connection->config().displayTarget()));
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
        m_schemaModel->relationForIndex(m_sidebar->view()->currentIndex());
    if (ref.relation.isEmpty()) {
        return;
    }
    addTableTab(m_schemaModel->connectionForIndex(m_sidebar->view()->currentIndex()),
                ref.schema,
                ref.relation);
}

void MainWindow::openMoreDatabases() {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr || !connection->isOpen()) {
        return;
    }

    DatabasePicker picker(*connection, this);
    if (runDialog(picker) != QDialog::Accepted) {
        return;
    }

    const db::ConnectionConfig source = connection->config();
    const QString password = ConnectionManager::rememberedPassword(source);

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

        ConnectionManager::remember(config, password);

        if (m_workspaceUsable &&
            !m_workspace.saveConnection(config, static_cast<int>(m_connections->all().size()))) {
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

    // Workspace row, keyring entry and the object itself. Tabs, tree rows and
    // the completion catalog let go on `removing`, before any of it happens.
    m_connections->forget(connection);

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
    static_cast<void>(runDialog(dialog));
}

void MainWindow::applySettings() {
    if (m_settings == nullptr) {
        return;
    }
    // Forget saved editors immediately, including at startup. Waiting until
    // close would leave their text saved after the user has opted out.
    if (!m_settings->rememberSqlEditorContents() && m_workspaceUsable &&
        !m_workspace.replaceTabs({})) {
        statusBar()->showMessage(
            tr("Could not remove saved SQL editor contents. Check that the workspace is "
               "writable and has free space."),
            20000);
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

void MainWindow::showHistory() {
    if (!m_workspaceUsable || m_settings == nullptr) {
        return;
    }
    HistoryDialog dialog(m_workspace, *m_settings, this);
    if (runDialog(dialog) != QDialog::Accepted || dialog.chosenStatement().isEmpty()) {
        return;
    }
    // Into a console rather than run: a statement out of history is one the
    // user is about to look at again, not one they asked to repeat.
    addQueryTab(currentTabConnection(), dialog.chosenStatement());
}

void MainWindow::showShortcuts() {
    ShortcutHelp help(m_commands, this);
    static_cast<void>(runDialog(help));
}

void MainWindow::runSqlFile(const QString& chosenPath) {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr || !connection->isOpen()) {
        return;
    }
    const QString path =
        !chosenPath.isEmpty()
            ? chosenPath
            : QFileDialog::getOpenFileName(
                  this, tr("Run SQL file"), QString(), tr("SQL files (*.sql);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    auto* tab = new ScriptTab(
        connection,
        path,
        [this](const db::ConnectionConfig& config,
               QObject* context,
               std::function<void(const QString&)> then) {
            m_connections->withPassword(config, context, std::move(then));
        },
        m_tabs);
    connect(tab, &ScriptTab::runningChanged, this, [this] { m_commands.contextChanged(); });
    connect(tab, &ScriptTab::resultsChanged, this, [this] { m_commands.contextChanged(); });
    connect(tab, &ScriptTab::exportRequested, this, [this, tab] {
        m_tabs->setCurrentWidget(tab);
        m_data->exportResult();
    });
    connect(tab, &ScriptTab::exportAllRequested, this, [this, tab] {
        m_tabs->setCurrentWidget(tab);
        m_data->exportAllResults();
    });
    const int index = m_tabs->addTab(tab, QFileInfo(path).fileName());
    m_tabs->setTabToolTip(index, escapeForTooltip(path));
    m_tabs->setCurrentIndex(index);
    updateEmptyState();
    updateWindowTitle();
    updateHeader();
    m_commands.contextChanged();
}

QueryTab* MainWindow::openSqlFile(const QString& chosenPath) {
    const QString path =
        !chosenPath.isEmpty()
            ? chosenPath
            : QFileDialog::getOpenFileName(
                  this, tr("Open SQL file"), QString(), tr("SQL files (*.sql);;All files (*)"));
    if (path.isEmpty()) {
        return nullptr;
    }
    const QString canonical = QFileInfo(path).canonicalFilePath();
    for (int index = 0; index < m_tabs->count(); ++index) {
        auto* open = qobject_cast<QueryTab*>(m_tabs->widget(index));
        if (open != nullptr && !open->filePath().isEmpty() && !canonical.isEmpty() &&
            QFileInfo(open->filePath()).canonicalFilePath() == canonical) {
            m_tabs->setCurrentIndex(index);
            return open;
        }
    }

    const app::SqlFileRead read = app::SqlFile::read(path);
    if (!read.ok()) {
        app::Connection* connection = selectedConnection();
        if (read.bytes > app::SqlFile::kMaxEditorBytes && connection != nullptr &&
            connection->isOpen()) {
            // Too big to edit is not too big to run: the script runner
            // streams it, and that is what a file this size is for.
            if (QMessageBox::question(this,
                                      tr("File too large to edit"),
                                      tr("%1\n\nCheck it and run it on %2 instead?")
                                          .arg(read.error, connection->config().name),
                                      QMessageBox::Yes | QMessageBox::No,
                                      QMessageBox::Yes) == QMessageBox::Yes) {
                runSqlFile(path);
            }
        } else {
            QMessageBox::warning(this, tr("Could not open file"), read.error);
        }
        return nullptr;
    }

    QueryTab* tab = addQueryTab(connectionForNewTab());
    // Large mode before the text goes in, so the highlighter never sees it.
    tab->setFile(path, read.format, app::SqlFile::isLarge(read.bytes));
    tab->setText(read.text);
    tab->setModified(false);
    updateTabPresentation(tab);
    return tab;
}

bool MainWindow::saveTab(QueryTab* tab, bool askForPath) {
    if (tab == nullptr) {
        return false;
    }
    QString path = tab->filePath();
    if (path.isEmpty() || askForPath) {
        path = QFileDialog::getSaveFileName(
            this, tr("Save SQL file"), path, tr("SQL files (*.sql);;All files (*)"));
        if (path.isEmpty()) {
            return false;
        }
    }
    // A new name keeps the line endings of the file it came from; a console
    // saved for the first time is plain "\n" UTF-8.
    const QString error = app::SqlFile::write(path, tab->text(), tab->fileFormat());
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Could not save file"), error);
        return false;
    }
    const qint64 bytes = QFileInfo(path).size();
    tab->setFile(path, tab->fileFormat(), tab->isLargeFile() || app::SqlFile::isLarge(bytes));
    tab->setModified(false);
    updateTabPresentation(tab);
    statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(path)), 4000);
    return true;
}

void MainWindow::updateTabPresentation(QueryTab* tab) {
    const int index = m_tabs->indexOf(tab);
    if (index < 0) {
        return;
    }
    app::Connection* connection = tab->connection();
    if (tab->filePath().isEmpty()) {
        m_tabs->setTabText(index, tabLabelFor(connection));
        return;
    }
    const QString name = QFileInfo(tab->filePath()).fileName();
    m_tabs->setTabText(index, tab->isModified() ? QStringLiteral("%1 \u2022").arg(name) : name);
    const QString target = connection == nullptr
                               ? tr("Not connected")
                               : QStringLiteral("%1\n%2").arg(connection->config().name,
                                                              connection->config().displayTarget());
    m_tabs->setTabToolTip(index,
                          escapeForTooltip(QStringLiteral("%1\n%2").arg(
                              QDir::toNativeSeparators(tab->filePath()), target)));
}

void MainWindow::closeCurrentTab() {
    static_cast<void>(closeTabAt(m_tabs->currentIndex()));
}

bool MainWindow::closeTabAt(int index) {
    if (index < 0 || index >= m_tabs->count()) {
        return false;
    }
    QWidget* widget = m_tabs->widget(index);
    // Closing a running file rolls it back; that is worth one question, since
    // the run may have been going for minutes.
    if (const auto* script = qobject_cast<ScriptTab*>(widget);
        script != nullptr && script->isRunning() &&
        QMessageBox::question(this,
                              tr("Stop the run?"),
                              tr("%1 is still running. Closing the tab rolls it back.")
                                  .arg(QFileInfo(script->path()).fileName()),
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) != QMessageBox::Yes) {
        return false;
    }
    // A file with unsaved changes: the one place closing loses work the user
    // has every reason to think is kept.
    if (auto* tab = qobject_cast<QueryTab*>(widget);
        tab != nullptr && !tab->filePath().isEmpty() && tab->isModified()) {
        m_tabs->setCurrentIndex(index);
        const auto answer = QMessageBox::question(
            this,
            tr("Save changes?"),
            tr("%1 has changes that are not saved.").arg(QFileInfo(tab->filePath()).fileName()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save);
        if (answer == QMessageBox::Cancel || answer == QMessageBox::Escape ||
            (answer == QMessageBox::Save && !saveTab(tab, false))) {
            return false;
        }
    }
    m_tabs->removeTab(index);
    delete widget;
    updateEmptyState();
    updateWindowTitle();
    m_commands.contextChanged();
    return true;
}

void MainWindow::wireConnection(app::Connection* connection) {
    // A dropped link is told to the user once, plainly, rather than being
    // discovered when their next statement fails with something cryptic.
    connect(connection,
            &app::Connection::connectionLost,
            this,
            [this, connection](const core::Error& error) {
                statusBar()->showMessage(
                    tr("%1 disconnected — %2  Press %3 to reconnect.")
                        .arg(connection->config().name,
                             error.message(),
                             QKeySequence::fromString(QStringLiteral("Shift+F5"),
                                                      QKeySequence::PortableText)
                                 .toString(QKeySequence::NativeText)),
                    0);
                m_commands.contextChanged();
            });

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
        if (app::Connection* fromTree = m_sidebar->selectedConnection(); fromTree != nullptr) {
            return fromTree;
        }
    }
    return currentTabConnection();
}

void MainWindow::chooseSchemas() {
    app::Connection* connection = selectedConnection();
    if (connection == nullptr || !connection->isOpen()) {
        return;
    }

    SchemaPicker picker(*connection, this);
    if (runDialog(picker) != QDialog::Accepted) {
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
        for (const app::Connection* existing : m_connections->all()) {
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

db::TableQuery MainWindow::selectedRelation() const {
    const SchemaTreeModel::RelationRef ref = m_sidebar->selectedRelation();
    db::TableQuery target;
    target.schema = ref.schema;
    target.relation = ref.relation;
    return m_data->relationInFront(target);
}

void MainWindow::showSidebarMenu(const QPoint& position) {
    const QModelIndex index = m_sidebar->view()->indexAt(position);
    if (index.isValid()) {
        // Right-clicking acts on what was clicked, not on whatever happened to
        // be selected before.
        m_sidebar->view()->setCurrentIndex(index);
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

    // What is offered depends on what was clicked. One flat list of every
    // command was the same fifteen items on a column as on a server, most of
    // them about something else -- and a menu that is always the same is a
    // menu nobody reads.
    const auto kind =
        static_cast<SchemaTreeModel::NodeKind>(index.data(SchemaTreeModel::kNodeKindRole).toInt());
    const QString name = index.data(Qt::DisplayRole).toString();

    if (index.isValid() && !name.isEmpty()) {
        QAction* copy = menu.addAction(tr("Copy name"));
        connect(copy, &QAction::triggered, this, [name] {
            QGuiApplication::clipboard()->setText(name);
        });
        menu.addSeparator();
    }

    // Browsing is a double click and exporting is about the grid in front, not
    // the table clicked; both stay in the palette and on their shortcuts.
    if (kind == SchemaTreeModel::NodeKind::Relation) {
        addCommand(QStringLiteral("data.structure"));
        addCommand(QStringLiteral("data.copyDdl"));
        addCommand(QStringLiteral("data.import"));
        menu.addSeparator();
    }

    addCommand(QStringLiteral("query.newConsole"));
    menu.addSeparator();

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

    // On a server or a database row the connection *is* what was clicked, so
    // its actions are the menu. Deeper down they are about something the user
    // did not click, and go behind one entry.
    if (kind == SchemaTreeModel::NodeKind::Server ||
        kind == SchemaTreeModel::NodeKind::Connection || !index.isValid()) {
        connectionCommands(menu);
    } else {
        QMenu* submenu = menu.addMenu(tr("Connection"));
        connectionCommands(*submenu);
    }

    menu.exec(m_sidebar->view()->viewport()->mapToGlobal(position));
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

    const int result = runDialog(dialog);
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
        for (const app::Connection* existing : m_connections->all()) {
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

    ConnectionManager::remember(connection->config(), dialog.password());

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
        if (tab->filePath().isEmpty()) {
            m_tabs->setTabText(index, tabLabelFor(connection));
        } else {
            updateTabPresentation(tab);
        }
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
    const bool hasConnections = !m_connections->empty();
    m_sidebar->setHasConnections(hasConnections);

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
    m_tabsEmpty->applyTheme();
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(i))) {
            tab->applyTheme();
        } else if (auto* script = qobject_cast<ScriptTab*>(m_tabs->widget(i))) {
            script->applyTheme();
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

    if (connection == nullptr) {
        return QStringLiteral("%1 %2").arg(tr("No connection")).arg(existing + 1);
    }

    // The database, not the connection name. Every database opened on one
    // server is a connection of its own sharing that server's name, so two
    // consoles on different databases were both "local postgres 1" and "local
    // postgres 2" -- which says which tab, and nothing about which database
    // the statement in it is going to run against.
    const db::ConnectionConfig& config = connection->config();
    const QString base = config.database.isEmpty() ? config.name : config.database;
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
    if (auto* script = qobject_cast<ScriptTab*>(widget)) {
        return script->connection();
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
    return m_connections->add(config, password);
}

app::Connection* MainWindow::addSavedConnection(const db::ConnectionConfig& config) {
    return m_connections->addSaved(config);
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

    m_connections->reopen(connection);
    refreshConnectionPresentation(connection);
    m_commands.contextChanged();
}

QueryTab* MainWindow::addQueryTab(app::Connection* connection, const QString& sql) {
    auto* tab = new QueryTab(connection, this);
    m_clipboard->bind(tab->editor());
    m_clipboard->bind(tab->resultGrid());
    // A run of several statements makes a grid per result; each needs the
    // same copy commands as the first.
    connect(tab, &QueryTab::gridAdded, this, [this](ResultGrid* grid) {
        m_clipboard->bind(grid);
        m_commands.contextChanged();
    });
    connect(tab, &QueryTab::exportAllRequested, this, [this] { m_data->exportAllResults(); });
    if (!sql.isEmpty()) {
        tab->setText(sql);
    }

    const int index = m_tabs->addTab(tab, tabLabelFor(connection));
    installCloseButton(index);
    // The whole target on hover: the label is the database, and which server
    // it is on is the other half of the answer.
    m_tabs->setTabToolTip(index,
                          connection == nullptr
                              ? tr("Not connected")
                              : QStringLiteral("%1\n%2").arg(connection->config().name,
                                                             connection->config().displayTarget()));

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
    connect(tab, &QueryTab::fileStateChanged, this, [this, tab] { updateTabPresentation(tab); });
    connect(tab, &QueryTab::runAsScriptRequested, this, [this](const QString& path) {
        runSqlFile(path);
    });

    // Recorded by the window, not the tab: whether a statement is kept is a
    // preference about the workspace, and a tab has no business knowing that
    // a workspace exists.
    connect(tab,
            &QueryTab::statementFinished,
            this,
            [this, connection](const QString& statement, qint64 durationMs, bool succeeded) {
                if (!m_workspaceUsable || m_settings == nullptr || !m_settings->keepHistory()) {
                    return;
                }
                app::HistoryEntry entry;
                entry.connectionId = connection == nullptr ? QString() : connection->config().id;
                entry.connectionName =
                    connection == nullptr ? QString() : connection->config().name;
                entry.statement = statement;
                entry.durationMs = durationMs;
                entry.succeeded = succeeded;
                static_cast<void>(m_workspace.recordHistory(entry));
            });

    connect(tab, &QueryTab::exportRequested, this, [this, tab] {
        m_tabs->setCurrentWidget(tab);
        m_data->exportResult();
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
    } else if (auto* script = qobject_cast<ScriptTab*>(m_tabs->currentWidget())) {
        script->cancel();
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
                tr("Connected. PostgreSQL %1, %2.")
                    .arg(m_testConnection->capabilities().serverVersionString(),
                         m_testConnection->capabilities().encryption == db::Encryption::Tls
                             ? tr("encrypted with TLS")
                             : tr("not encrypted")));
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
                // Testing a connection is where a person is actively changing
                // host, user and database, so the server's own sentence stays
                // one hover away rather than being lost behind our reading of
                // it.
                m_dialog->showTestResult(false, message, error.detail());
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

    const int result = runDialog(dialog);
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
        !m_workspace.saveConnection(config, static_cast<int>(m_connections->all().size()))) {
        // The connection still opens; it just will not come back next launch.
        // Saying so now beats a silent disappearance after a restart.
        QMessageBox::warning(this,
                             tr("Connection not saved"),
                             tr("The connection works, but could not be written to the "
                                "workspace: %1\n\nIt will not reappear after a restart. "
                                "Check that %2 is writable.")
                                 .arg(m_workspace.lastError(), m_workspace.path()));
    }

    ConnectionManager::remember(config, dialog.password());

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
    m_connections->setWorkspaceUsable(m_workspaceUsable);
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
    connect(m_settings.get(), &app::Settings::editorPersistenceSaveFailed, this, [this] {
        statusBar()->showMessage(
            tr("Could not save the SQL editor privacy preference. This choice applies only "
               "to this session and may reset after restarting. Check that the workspace "
               "is writable and has free space."),
            20000);
    });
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
        m_settings->restoreTabs() && m_settings->rememberSqlEditorContents()
            ? m_workspace.tabs()
            : QList<app::TabState>{};
    QStringList missing;
    for (const app::TabState& tab : savedTabs) {
        QueryTab* restored = nullptr;
        if (tab.filePath.isEmpty()) {
            restored = addQueryTab(byId.value(tab.connectionId), tab.sql);
        } else {
            // Read even when the edits were kept: the file says how it is
            // laid out on disk and whether it is large.
            const app::SqlFileRead read = app::SqlFile::read(tab.filePath);
            if (!read.ok() && tab.sql.isEmpty()) {
                missing.append(QDir::toNativeSeparators(tab.filePath));
                continue;
            }
            const qint64 bytes = read.ok() ? read.bytes : tab.sql.toUtf8().size();
            restored = addQueryTab(byId.value(tab.connectionId));
            restored->setFile(tab.filePath,
                              read.ok() ? read.format : app::SqlFileFormat{},
                              app::SqlFile::isLarge(bytes));
            restored->setText(tab.sql.isEmpty() ? read.text : tab.sql);
            restored->setModified(!tab.sql.isEmpty());
            updateTabPresentation(restored);
        }
        restored->setCursorPosition(tab.cursorPosition);
        restored->restoreSplitterState(tab.splitterState);
        if (tab.isCurrent) {
            currentIndex = m_tabs->indexOf(restored);
        }
    }
    if (currentIndex >= 0) {
        m_tabs->setCurrentIndex(currentIndex);
    }
    if (!missing.isEmpty()) {
        statusBar()->showMessage(
            tr("Not reopened, could not be read: %1").arg(missing.join(QStringLiteral(", "))),
            15000);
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
    for (const app::Connection* connection : m_connections->all()) {
        ok = m_workspace.saveConnection(connection->config(), order++) && ok;
    }

    QList<app::TabState> tabs;
    // Reopening and keeping statement history are separate choices. Editor
    // text is unredacted, so only this explicit preference permits saving it.
    if (m_settings != nullptr && m_settings->rememberSqlEditorContents()) {
        tabs.reserve(m_tabs->count());
        for (int index = 0; index < m_tabs->count(); ++index) {
            auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(index));
            if (tab == nullptr) {
                continue;
            }
            // A file tab that is saved is its file: only the path is kept.
            // Unsaved edits are kept the way a console's text is.
            const bool fileIsTheRecord = !tab->filePath().isEmpty() && !tab->isModified();
            tabs.append(app::TabState{.connectionId = tab->connection() != nullptr
                                                          ? tab->connection()->config().id
                                                          : QString(),
                                      .position = index,
                                      .sql = fileIsTheRecord ? QString() : tab->text(),
                                      .filePath = tab->filePath(),
                                      .cursorPosition = tab->cursorPosition(),
                                      .splitterState = tab->splitterState(),
                                      .isCurrent = index == m_tabs->currentIndex()});
        }
    }
    ok = m_workspace.replaceTabs(tabs) && ok;
    return ok;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // An open transaction is rolled back when the connection drops, so quitting
    // silently would discard work the user believes is pending. Asked, not
    // assumed -- and the wording says what quitting will do, not what it might.
    QStringList uncommitted;
    for (const app::Connection* connection : m_connections->all()) {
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

    // Unsaved edits to a file survive a restart only when editor text is
    // remembered; otherwise quitting is where they would quietly go.
    if (m_settings == nullptr || !m_settings->rememberSqlEditorContents() ||
        !m_settings->restoreTabs()) {
        QStringList unsaved;
        for (int index = 0; index < m_tabs->count(); ++index) {
            const auto* tab = qobject_cast<QueryTab*>(m_tabs->widget(index));
            if (tab != nullptr && !tab->filePath().isEmpty() && tab->isModified()) {
                unsaved.append(QFileInfo(tab->filePath()).fileName());
            }
        }
        if (!unsaved.isEmpty() &&
            QMessageBox::question(this,
                                  tr("Unsaved files"),
                                  tr("Changes to %1 are not saved and will be lost.")
                                      .arg(unsaved.join(QStringLiteral(", "))),
                                  QMessageBox::Discard | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Discard) {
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
