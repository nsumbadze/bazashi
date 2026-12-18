// SPDX-License-Identifier: GPL-3.0-or-later
//
// Browsing a table without writing SQL, against a real database.
//
// The unit tests cover what SQL gets composed. These cover what the user
// actually does: click a table, sort it, filter it, page through it -- and the
// two places that go wrong in a paged view, which are staying on a page that
// no longer exists and reporting a total that belongs to a different filter.

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>

#include <algorithm>

#include "../integration/PgTestFixture.h"
#include "app/ColumnFacts.h"
#include "app/Connection.h"
#include "app/SchemaCatalog.h"
#include "support/TestSupport.h"
#include "ui/ColumnMenu.h"
#include "ui/ExportRunner.h"
#include "ui/MainWindow.h"
#include "ui/PlainText.h"
#include "ui/QueryTab.h"
#include "ui/ResultTableModel.h"
#include "ui/SchemaTreeModel.h"
#include "ui/Sidebar.h"
#include "ui/StructureDialog.h"
#include "ui/TableTab.h"

using namespace bazashi;

class TestBrowse : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aTableOpensWithItsFirstPage();
    void clickingAColumnSortsOnTheServerAndThirdClickClears();
    void theColumnMenuFiltersTheColumnItWasOpenedOn();
    void typingAgainInAColumnCorrectsItsFilterRatherThanAddingASecond();
    void aDirectionIsChosenByNameRatherThanByClickingUntilItIsRight();
    void theRowsAndTheColumnWidthsSurviveARefresh();
    void aFilterChipTakesItsOwnFilterOff();
    void aFilterNarrowsTheRowsAndTheTotal();
    void filteringReturnsToTheFirstPage();
    void pagingWalksTheTableAndStopsAtTheEnds();
    void noPageSizeBelowFiveHundredIsOffered();
    void aValueThatLooksLikeSqlIsJustAValue();
    void aForeignKeyCanBeFollowedToTheRowItReferences();
    void aCompositeKeyIsNotOfferedAsFollowable();
    void theServersDatabasesCanBeListed();
    void aTableWithAPrimaryKeyBecomesEditable();
    void anEditIsQueuedThenAppliedAndVisibleAfterwards();
    void aReadOnlyConnectionIsNotEditable();
    void aNewConsoleOpensOnTheConnectionInFrontNotTheFirstOne();
    void theSidebarFilterHidesWhatDoesNotMatch();
    void aTableWithAKeyLetsTheGridStartAnEdit();
    void closeTabWorksOnABrowseTabToo();
    void theWholeTableCanBeExportedNotJustThePage();
    void theExportButtonAsksForTheRowsOnShow();
    void theStructureViewShowsIndexesAndConstraints();
    void theStructureViewCopiesTheTablesDdl();
    void theCopyDdlCommandPutsTheScriptOnTheClipboard();
    void tabsSayWhichDatabaseTheyRunAgainst();
    void aTablesMenuOffersStructureAndImportOnly();
    void doubleClickingATableInTheSidebarBrowsesIt();
    void aBrowseHeaderShowsTypesAndKeysFromItsOwnTable();

private:
    [[nodiscard]] app::Connection* open(ui::MainWindow& window);
    db::CommandSummary run(app::Connection& connection, const QString& sql);
    /// Waits until the tab has finished loading a page.
    [[nodiscard]] static bool settle(ui::TableTab* tab, QSignalSpy& refreshed, int count);
    /// Expands the sidebar down to app.customer and returns its row.
    [[nodiscard]] static QModelIndex customerInSidebar(ui::MainWindow& window);
};

void TestBrowse::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestBrowse::aNewConsoleOpensOnTheConnectionInFrontNotTheFirstOne() {
    ui::MainWindow window;

    db::ConnectionConfig first = test::configFromDsn();
    first.name = QStringLiteral("first");
    app::Connection* one = window.addConnection(first, test::passwordFromDsn());
    QSignalSpy openedOne(one, &app::Connection::opened);
    QVERIFY(test::waitForCount(openedOne, 1, 15000));

    db::ConnectionConfig second = test::configFromDsn();
    second.id = QStringLiteral("second-id");
    second.name = QStringLiteral("second");
    app::Connection* two = window.addConnection(second, test::passwordFromDsn());
    QSignalSpy openedTwo(two, &app::Connection::opened);
    QVERIFY(test::waitForCount(openedTwo, 1, 15000));

    // A browse tab is not a QueryTab. The old code asked for "the current
    // console", got nothing, and fell straight through to whichever connection
    // happened to be first in the list -- so every console opened on the wrong
    // data source as soon as a browse tab was in front.
    ui::TableTab* browse =
        window.addTableTab(two, QStringLiteral("app"), QStringLiteral("customer"));
    QVERIFY(browse != nullptr);
    QCOMPARE(window.tabAtIndex(window.tabCount() - 1), static_cast<QWidget*>(browse));

    QVERIFY(window.commands().invoke(QStringLiteral("query.newConsole")));
    auto* console = qobject_cast<ui::QueryTab*>(window.tabAtIndex(window.tabCount() - 1));
    QVERIFY(console != nullptr);
    QCOMPARE(console->connection(), two);
}

void TestBrowse::theSidebarFilterHidesWhatDoesNotMatch() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QTreeView* sidebar = window.sidebar()->view();
    const QModelIndex root = sidebar->model()->index(0, 0);
    QVERIFY(root.isValid());

    QVERIFY2(window.commands().invoke(QStringLiteral("view.filterSidebar")),
             "the filter must be reachable as a command, not only by clicking");
    // isHidden, not isVisible: the window is never shown in an offscreen test,
    // so nothing in it is "visible" and the assertion would test the harness.
    QVERIFY(!window.sidebar()->filterField()->isHidden());

    window.sidebar()->filterField()->setText(QStringLiteral("zzz-nothing-matches-this"));
    QVERIFY2(sidebar->isRowHidden(0, QModelIndex()),
             "a connection whose name and loaded children match nothing should be hidden");

    // And the filter has to let go again, or a stray keystroke empties the
    // sidebar with no way back short of a restart.
    window.sidebar()->filterField()->clear();
    QVERIFY(!sidebar->isRowHidden(0, QModelIndex()));

    window.sidebar()->filterField()->setText(connection->config().name);
    QVERIFY(!sidebar->isRowHidden(0, QModelIndex()));
}

void TestBrowse::aTableWithAKeyLetsTheGridStartAnEdit() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QVERIFY(tab != nullptr);
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));
    // The identity arrives with the column catalog query, separately from the
    // page, so it is waited for rather than assumed.
    QTRY_VERIFY_WITH_TIMEOUT(!tab->identityColumns().isEmpty(), 20000);
    QVERIFY(tab->isEditable());

    // The model being editable is not the same as the grid letting anyone edit
    // it. The view starts with no edit triggers at all, so for several commits
    // a browse tab with a perfectly good primary key could not be edited by
    // double-click, by F2, or by typing -- while every test passed, because
    // they all called setData on the model directly.
    auto* grid = tab->findChild<QTableView*>();
    QVERIFY(grid != nullptr);
    QVERIFY2(grid->editTriggers() != QAbstractItemView::NoEditTriggers,
             "a keyed table must be editable by a user gesture, not only by setData");
    QVERIFY(grid->editTriggers().testFlag(QAbstractItemView::DoubleClicked));

    // A console result has no identity, so its grid stays read-only.
    ui::QueryTab* console = window.addQueryTab(connection);
    QVERIFY(console != nullptr);
    auto* consoleGrid = console->findChild<QTableView*>();
    QVERIFY(consoleGrid != nullptr);
    QCOMPARE(consoleGrid->editTriggers(), QAbstractItemView::NoEditTriggers);
}

void TestBrowse::closeTabWorksOnABrowseTabToo() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QVERIFY(window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer")) !=
            nullptr);
    const int before = window.tabCount();
    QVERIFY(before > 0);

    // Ctrl+W did nothing at all on a browse tab: the command asked whether
    // there was a current *console*, and a browse tab is not one -- while the
    // handler behind it closes whatever is in front.
    QVERIFY2(window.commands().isEnabled(QStringLiteral("query.closeTab")),
             "closing a tab must not depend on the tab being a query console");
    QVERIFY(window.commands().invoke(QStringLiteral("query.closeTab")));
    QCOMPARE(window.tabCount(), before - 1);
}

void TestBrowse::theWholeTableCanBeExportedNotJustThePage() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    // A table with more rows than one page, so "the loaded rows" and "the
    // whole table" are different answers.
    QSignalSpy setup(connection, &app::Connection::resultFinished);
    const QString ddl = QStringLiteral(
        "CREATE TABLE IF NOT EXISTS app.export_all AS "
        "SELECT generate_series(1, 25) AS id, 'row ' || generate_series(1, 25) AS note");
    core::QuerySourceSpan span;
    span.submittedText = ddl;
    span.editorLengthUtf16 = static_cast<int>(ddl.size());
    connection->execute(ddl, span);
    QVERIFY(test::waitForCount(setup, 1, 20000));

    db::TableQuery query;
    query.schema = QStringLiteral("app");
    query.relation = QStringLiteral("export_all");
    query.limit = 5;

    const db::BoundStatement statement = app::Connection::selectAllStatement(query);
    // No LIMIT: the whole point. A paged statement with a large limit would
    // still cut the file short on a table that grew since the count.
    QVERIFY2(!statement.sql.contains(QStringLiteral("LIMIT")), qPrintable(statement.sql));

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("all.csv"));

    const quint64 execution = connection->executeBound(statement.sql, statement.parameters);
    auto* streaming = new ui::StreamingExport(*connection, execution, path, db::ExportOptions{});
    QSignalSpy finished(streaming, &ui::StreamingExport::finished);
    QSignalSpy failed(streaming, &ui::StreamingExport::failed);

    QVERIFY2(test::waitForCount(finished, 1, 20000),
             failed.isEmpty() ? "the export never finished"
                              : qPrintable(failed.at(0).at(0).toString()));
    QCOMPARE(finished.at(0).at(0).toULongLong(), quint64{25});

    QFile written(path);
    QVERIFY(written.open(QIODevice::ReadOnly));
    const QStringList lines =
        QString::fromUtf8(written.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    // Header plus every row, not the five a page would have held.
    QCOMPARE(lines.size(), 26);
    QCOMPARE(lines.first(), QStringLiteral("id,note"));

    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.export_all"));
}

db::CommandSummary TestBrowse::run(app::Connection& connection, const QString& sql) {
    QSignalSpy finished(&connection, &app::Connection::resultFinished);
    core::QuerySourceSpan span;
    span.submittedText = sql;
    span.editorLengthUtf16 = static_cast<int>(sql.size());
    const quint64 id = connection.execute(sql, span);

    // By id, not "the first result". A connection emits resultFinished for its
    // own catalog queries -- the schema tree's and the completion catalog's --
    // as well as for user statements, so waiting for the first one is asserting
    // that nothing else in the application is busy. It is not: this returned as
    // soon as a catalog query landed, which let the structure test read the
    // catalog before its CREATE INDEX had run and see one index where it had
    // just made two.
    const int index = test::waitForResult(finished, id, 20000);
    if (index < 0) {
        return {};
    }
    return finished.at(index).at(1).value<db::CommandSummary>();
}

void TestBrowse::theExportButtonAsksForTheRowsOnShow() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    // Outside the window, so that a click is only the request: inside it, the
    // window would answer with the export dialog, which is the route the menu
    // and the shortcut already take.
    ui::TableTab tab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    tab.show();
    QSignalSpy refreshed(&tab, &ui::TableTab::refreshed);
    auto* button = tab.findChild<QToolButton*>(QStringLiteral("resultExport"));
    QVERIFY(button != nullptr);
    QVERIFY(button->toolTip().contains(QStringLiteral("Ctrl+Shift+E")));
    // In the header, beside the paging, and with nothing to export yet.
    auto* header = tab.findChild<QWidget*>(QStringLiteral("browseHeader"));
    QVERIFY(header != nullptr && header->isAncestorOf(button));
    QVERIFY(!button->isEnabled());

    QVERIFY(settle(&tab, refreshed, 1));
    QVERIFY(button->isVisible());
    QVERIFY(button->isEnabled());

    const QSignalSpy requested(&tab, &ui::TableTab::exportRequested);
    button->click();
    QCOMPARE(requested.count(), 1);
}

void TestBrowse::theStructureViewShowsIndexesAndConstraints() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    // A table with the three things the schema tree cannot show: an index that
    // is not the primary key, a foreign key, and a check.
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.structure_child"));
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.structure_parent"));
    QVERIFY(
        !run(*connection, QStringLiteral("CREATE TABLE app.structure_parent (id int PRIMARY KEY)"))
             .error.isError());
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE TABLE app.structure_child ("
                                "  id int PRIMARY KEY,"
                                "  parent_id int REFERENCES app.structure_parent(id),"
                                "  amount int CONSTRAINT amount_positive CHECK (amount > 0))"))
                 .error.isError());
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE INDEX structure_child_parent_idx "
                                "ON app.structure_child (parent_id)"))
                 .error.isError());

    ui::StructureDialog dialog(
        *connection, QStringLiteral("app"), QStringLiteral("structure_child"));
    QTRY_VERIFY_WITH_TIMEOUT(dialog.sectionsForTesting().size() == 3, 20000);

    const QStringList sections = dialog.sectionsForTesting();
    QVERIFY2(sections.at(0).contains(QStringLiteral("Columns (3)")),
             qPrintable(sections.join(u'|')));
    // Primary key index plus the one just created.
    QVERIFY2(sections.at(1).contains(QStringLiteral("Indexes (2)")),
             qPrintable(sections.join(u'|')));
    // Kinds, not a count. PostgreSQL 17 started reporting NOT NULL in
    // pg_constraint, so the number differs between the two servers this suite
    // runs against -- and what matters is that the three things the schema
    // tree cannot show are all here: an index that is not the key, a foreign
    // key, and a check. Each of them explains a rejected write or a
    // sequential scan that is otherwise unaccountable.
    const QStringList rows = dialog.rowsForTesting();
    const QString joined = rows.join(QLatin1Char('\n'));
    QVERIFY2(joined.contains(QStringLiteral("structure_child_parent_idx | index")),
             qPrintable(joined));
    QVERIFY2(joined.contains(QStringLiteral("| foreign key")), qPrintable(joined));
    QVERIFY2(joined.contains(QStringLiteral("amount_positive | check")), qPrintable(joined));

    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.structure_child"));
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.structure_parent"));
}

void TestBrowse::theStructureViewCopiesTheTablesDdl() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.ddl_copy"));
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE TABLE app.ddl_copy (id int PRIMARY KEY, note text)"))
                 .error.isError());
    QGuiApplication::clipboard()->clear();

    ui::StructureDialog dialog(*connection, QStringLiteral("app"), QStringLiteral("ddl_copy"));
    QPushButton* button = dialog.copyDdlButton();
    QVERIFY(button != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(button->isEnabled(), 20000);

    QTest::mouseClick(button, Qt::LeftButton);
    const QString copied = QGuiApplication::clipboard()->text();
    QVERIFY2(copied.startsWith(QStringLiteral("CREATE TABLE app.ddl_copy (")), qPrintable(copied));
    QVERIFY(copied.contains(QStringLiteral("PRIMARY KEY (id)")));
    QTRY_VERIFY_WITH_TIMEOUT(dialog.sectionsForTesting().size() == 3, 20000);
    QCOMPARE(dialog.statusText(), QStringLiteral("Copied DDL for app.ddl_copy"));

    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.ddl_copy"));
}

void TestBrowse::theCopyDdlCommandPutsTheScriptOnTheClipboard() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.ddl_command"));
    QVERIFY(
        !run(*connection, QStringLiteral("CREATE TABLE app.ddl_command (id int)")).error.isError());
    QGuiApplication::clipboard()->clear();

    // A browse tab in front is the relation the command acts on, the same way
    // the structure command finds it.
    QVERIFY(window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("ddl_command")) !=
            nullptr);
    QVERIFY(window.commands().isEnabled(QStringLiteral("data.copyDdl")));
    QVERIFY(window.commands().invoke(QStringLiteral("data.copyDdl")));

    QTRY_VERIFY_WITH_TIMEOUT(!QGuiApplication::clipboard()->text().isEmpty(), 20000);
    const QString copied = QGuiApplication::clipboard()->text();
    QVERIFY2(copied.startsWith(QStringLiteral("CREATE TABLE app.ddl_command (")),
             qPrintable(copied));
    QCOMPARE(window.statusBar()->currentMessage(),
             QStringLiteral("Copied DDL for app.ddl_command"));

    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.ddl_command"));
}

void TestBrowse::tabsSayWhichDatabaseTheyRunAgainst() {
    ui::MainWindow window;

    // Two databases on one server. They are separate connections -- PostgreSQL
    // cannot switch database on an open one -- and they share the server's
    // name, so a tab labelled with that name says which tab and nothing about
    // which database the statement in it will run against.
    db::ConnectionConfig first = test::configFromDsn();
    first.name = QStringLiteral("local postgres");
    app::Connection* one = window.addConnection(first, test::passwordFromDsn());
    QSignalSpy openedOne(one, &app::Connection::opened);
    QVERIFY(test::waitForCount(openedOne, 1, 15000));

    db::ConnectionConfig second = test::configFromDsn();
    second.id = QStringLiteral("second-database");
    second.name = QStringLiteral("local postgres");
    second.database = QStringLiteral("postgres");
    app::Connection* two = window.addConnection(second, test::passwordFromDsn());
    QSignalSpy openedTwo(two, &app::Connection::opened);
    QVERIFY(test::waitForCount(openedTwo, 1, 15000));

    ui::QueryTab* onFirst = window.addQueryTab(one);
    ui::QueryTab* onSecond = window.addQueryTab(two);
    QVERIFY(onFirst != nullptr);
    QVERIFY(onSecond != nullptr);

    const int firstIndex = window.tabCount() - 2;
    const int secondIndex = window.tabCount() - 1;
    auto* tabs = window.findChild<QTabWidget*>();
    QVERIFY(tabs != nullptr);

    const QString firstLabel = tabs->tabText(firstIndex);
    const QString secondLabel = tabs->tabText(secondIndex);
    QVERIFY2(firstLabel != secondLabel,
             qPrintable(QStringLiteral("both tabs are called %1").arg(firstLabel)));
    QVERIFY2(firstLabel.contains(first.database), qPrintable(firstLabel));
    QVERIFY2(secondLabel.contains(QStringLiteral("postgres")), qPrintable(secondLabel));

    // And the server is on hover, which is the other half of the answer.
    QVERIFY2(tabs->tabToolTip(secondIndex).contains(QStringLiteral("local postgres")),
             qPrintable(tabs->tabToolTip(secondIndex)));
    QVERIFY2(tabs->tabToolTip(secondIndex).contains(second.host),
             qPrintable(tabs->tabToolTip(secondIndex)));
}

app::Connection* TestBrowse::open(ui::MainWindow& window) {
    db::ConnectionConfig config = test::configFromDsn();
    config.name = QStringLiteral("browse");
    app::Connection* connection = window.addConnection(config, test::passwordFromDsn());
    QSignalSpy opened(connection, &app::Connection::opened);
    return test::waitForCount(opened, 1, 15000) ? connection : nullptr;
}

bool TestBrowse::settle(ui::TableTab* tab, QSignalSpy& refreshed, int count) {
    // Counted refreshes, not counted statements. Two statements go out per
    // refresh -- three on the first, which also fetches the foreign keys --
    // and they finish in either order, so counting `resultFinished` was
    // reading a total that belonged to the previous query. Adding the
    // foreign-key query is what exposed it.
    Q_UNUSED(tab);
    return test::waitForCount(refreshed, count, 20000);
}

QModelIndex TestBrowse::customerInSidebar(ui::MainWindow& window) {
    QTreeView* view = window.sidebar()->view();
    QAbstractItemModel* model = view->model();
    // Loads one level and waits for the load to finish, not for rows to
    // appear: the children are searched afterwards.
    const auto expand = [view, model](const QModelIndex& index) {
        view->expand(index);
        if (model->canFetchMore(index)) {
            model->fetchMore(index);
        }
        QElapsedTimer elapsed;
        elapsed.start();
        while (model->canFetchMore(index) && elapsed.elapsed() < 15000) {
            QTest::qWait(5);
        }
        QTest::qWait(50);
    };
    // Not QTRY_VERIFY: it returns void, and this returns the row. An invalid
    // index is what the caller checks.
    const auto waitFor = [](const auto& condition) {
        QElapsedTimer elapsed;
        elapsed.start();
        while (!condition() && elapsed.elapsed() < 15000) {
            QTest::qWait(5);
        }
    };
    const auto child = [model](const QModelIndex& parent, const QString& name) {
        for (int row = 0; row < model->rowCount(parent); ++row) {
            const QModelIndex candidate = model->index(row, 0, parent);
            if (candidate.data().toString() == name) {
                return candidate;
            }
        }
        return QModelIndex();
    };

    const QModelIndex server = model->index(0, 0);
    expand(server);
    const QModelIndex connection = model->index(0, 0, server);
    expand(connection);
    waitFor([&] { return child(connection, QStringLiteral("app")).isValid(); });
    const QModelIndex schema = child(connection, QStringLiteral("app"));
    expand(schema);
    waitFor([&] { return child(schema, QStringLiteral("customer")).isValid(); });
    return child(schema, QStringLiteral("customer"));
}

void TestBrowse::aTablesMenuOffersStructureAndImportOnly() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);
    window.show();

    const QModelIndex customer = customerInSidebar(window);
    QVERIFY(customer.isValid());
    QCOMPARE(static_cast<ui::SchemaTreeModel::NodeKind>(
                 customer.data(ui::SchemaTreeModel::kNodeKindRole).toInt()),
             ui::SchemaTreeModel::NodeKind::Relation);

    QTreeView* view = window.sidebar()->view();
    view->scrollTo(customer);
    const QPoint position = view->visualRect(customer).center();
    QCOMPARE(view->indexAt(position), customer);

    QStringList entries;
    bool startsOrEndsWithSeparator = false;
    bool doublesASeparator = false;
    QTimer::singleShot(0, &window, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        const auto actions = menu->actions();
        startsOrEndsWithSeparator =
            !actions.isEmpty() && (actions.front()->isSeparator() || actions.back()->isSeparator());
        for (qsizetype i = 0; i < actions.size(); ++i) {
            entries << (actions.at(i)->isSeparator() ? QStringLiteral("--")
                                                     : actions.at(i)->text());
            if (i > 0 && actions.at(i)->isSeparator() && actions.at(i - 1)->isSeparator()) {
                doublesASeparator = true;
            }
        }
        menu->close();
    });
    emit view->customContextMenuRequested(position);
    QVERIFY2(!entries.isEmpty(), "the sidebar menu never opened");
    const QString shown = entries.join(QLatin1Char('|'));

    // Browsing is a double click and exporting is about the grid in front;
    // neither belongs on a table's menu, nor does a second way to a console.
    QVERIFY2(!entries.contains(QStringLiteral("Browse data")), qPrintable(shown));
    QVERIFY2(!entries.contains(QStringLiteral("Export result\u2026")), qPrintable(shown));
    QVERIFY2(!entries.contains(QStringLiteral("Open in a query console")), qPrintable(shown));
    QVERIFY2(entries.contains(QStringLiteral("Table structure\u2026")), qPrintable(shown));
    QVERIFY2(entries.contains(QStringLiteral("Import CSV\u2026")), qPrintable(shown));
    QVERIFY2(!startsOrEndsWithSeparator, qPrintable(shown));
    QVERIFY2(!doublesASeparator, qPrintable(shown));

    // The commands themselves are still there, for the palette and the keys.
    QVERIFY(window.commands().find(QStringLiteral("data.browse")) != nullptr);
    QVERIFY(window.commands().find(QStringLiteral("data.export")) != nullptr);
    QVERIFY2(window.commands().isEnabled(QStringLiteral("data.browse")),
             "the right-clicked table is selected, so Ctrl+B still browses it");
}

void TestBrowse::doubleClickingATableInTheSidebarBrowsesIt() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);
    window.show();

    const QModelIndex customer = customerInSidebar(window);
    QVERIFY(customer.isValid());
    const int before = window.tabCount();

    emit window.sidebar()->view()->doubleClicked(customer);
    QCOMPARE(window.tabCount(), before + 1);
    auto* tab = qobject_cast<ui::TableTab*>(window.tabAtIndex(window.tabCount() - 1));
    QVERIFY2(tab != nullptr, "a double click on a table must open a browse tab");
    QCOMPARE(tab->query().schema, QStringLiteral("app"));
    QCOMPARE(tab->query().relation, QStringLiteral("customer"));
}

void TestBrowse::aTableOpensWithItsFirstPage() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    // 2,000 rows: more than one default page.
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("order"));
    QVERIFY(tab != nullptr);
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    QCOMPARE(tab->query().schema, QStringLiteral("app"));
    QCOMPARE(tab->query().relation, QStringLiteral("order"));
    // Opening a table is 500 rows unless the preferences say otherwise.
    QCOMPARE(tab->query().limit, 500);
    QVERIFY2(tab->rowsLoaded() > 0, "no rows came back");
    // Bounded: the page is a page, not the table.
    QCOMPARE(tab->rowsLoaded(), tab->query().limit);
    QVERIFY2(tab->totalRows() > tab->rowsLoaded(),
             "the total should exceed one page of this fixture");
}

void TestBrowse::clickingAColumnSortsOnTheServerAndThirdClickClears() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    tab->toggleSort(QStringLiteral("id"));
    QCOMPARE(tab->query().sort.size(), 1);
    QCOMPARE(tab->query().sort.first().column, QStringLiteral("id"));
    QCOMPARE(tab->query().sort.first().direction, db::SortDirection::Ascending);

    tab->toggleSort(QStringLiteral("id"));
    QCOMPARE(tab->query().sort.first().direction, db::SortDirection::Descending);

    // Third click clears it: without that there is no way back to the server's
    // own order once a column has been clicked.
    tab->toggleSort(QStringLiteral("id"));
    QVERIFY(tab->query().sort.isEmpty());

    // Waited on the state, not on a count of refreshes. Three clicks in a row
    // supersede each other -- a refresh that has been replaced correctly never
    // announces itself -- so "three clicks means three refreshes" is false.
    QTRY_VERIFY_WITH_TIMEOUT(tab->rowsLoaded() > 0 && tab->totalRows() >= 0, 20000);
}

void TestBrowse::theColumnMenuFiltersTheColumnItWasOpenedOn() {
    // The whole point of moving the filter onto the header: you type into the
    // column you are pointing at, instead of picking it out of a combo box
    // that says nothing about where you are looking.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    int email = -1;
    for (int section = 0; section < tab->resultModel()->columns().size(); ++section) {
        if (tab->resultModel()->columns().at(section).name == QStringLiteral("email")) {
            email = section;
            break;
        }
    }
    QVERIFY(email >= 0);

    tab->openColumnMenu(email);
    ui::ColumnMenu* menu = tab->columnMenu();
    QVERIFY(menu != nullptr);
    menu->valueField()->setText(QStringLiteral("user1"));
    QTest::keyClick(menu->valueField(), Qt::Key_Return);

    QCOMPARE(tab->query().filters.size(), 1);
    QCOMPARE(tab->query().filters.first().column, QStringLiteral("email"));
    QCOMPARE(tab->query().filters.first().value, QStringLiteral("user1"));
    QVERIFY(settle(tab, refreshed, 2));
    QVERIFY2(tab->totalRows() > 0, "the filter matched nothing, so it proves nothing");
}

void TestBrowse::typingAgainInAColumnCorrectsItsFilterRatherThanAddingASecond() {
    // `email contains a AND email contains b` is not what anybody means by
    // changing their mind about what they were searching for.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    tab->setColumnFilter(db::ColumnFilter{.column = QStringLiteral("email"),
                                          .op = db::FilterOperator::Contains,
                                          .value = QStringLiteral("user1")});
    QCOMPARE(tab->query().filters.size(), 1);

    tab->setColumnFilter(db::ColumnFilter{.column = QStringLiteral("email"),
                                          .op = db::FilterOperator::Contains,
                                          .value = QStringLiteral("user2")});
    QCOMPARE(tab->query().filters.size(), 1);
    QCOMPARE(tab->query().filters.first().value, QStringLiteral("user2"));

    // Another column is another filter, though: two columns narrowing the same
    // page is the one case where AND is what was meant.
    tab->setColumnFilter(db::ColumnFilter{.column = QStringLiteral("country"),
                                          .op = db::FilterOperator::Equals,
                                          .value = QStringLiteral("PL")});
    QCOMPARE(tab->query().filters.size(), 2);

    tab->clearColumnFilter(QStringLiteral("email"));
    QCOMPARE(tab->query().filters.size(), 1);
    QCOMPARE(tab->query().filters.first().column, QStringLiteral("country"));
    QTRY_VERIFY_WITH_TIMEOUT(tab->totalRows() >= 0, 20000);
}

void TestBrowse::aDirectionIsChosenByNameRatherThanByClickingUntilItIsRight() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    // Descending first, which the click cycle could only reach by going
    // through ascending and a whole extra round trip to the server.
    tab->setSort(QStringLiteral("id"), db::SortDirection::Descending);
    QCOMPARE(tab->query().sort.size(), 1);
    QCOMPARE(tab->query().sort.first().direction, db::SortDirection::Descending);
    QVERIFY(settle(tab, refreshed, 2));

    // Asking for the same direction again is not a reason to re-run: the
    // answer on screen is already that answer.
    const int before = refreshed.size();
    tab->setSort(QStringLiteral("id"), db::SortDirection::Descending);
    QCOMPARE(refreshed.size(), before);

    tab->setSort(QStringLiteral("id"), db::SortDirection::Ascending);
    QVERIFY(settle(tab, refreshed, 3));
    QCOMPARE(tab->query().sort.first().direction, db::SortDirection::Ascending);

    tab->clearSort();
    QVERIFY(tab->query().sort.isEmpty());
    QVERIFY(settle(tab, refreshed, 4));
}

void TestBrowse::theRowsAndTheColumnWidthsSurviveARefresh() {
    // Sorting used to empty the grid the instant the statement went out and
    // refit every column when the rows came back: a flash on a fast
    // connection, an empty window on a slow one, and a column the user had
    // widened snapping back to its measured width either way.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));
    QVERIFY(tab->rowsLoaded() > 0);

    auto* grid = tab->findChild<QTableView*>();
    QVERIFY(grid != nullptr);
    grid->setColumnWidth(1, 275);

    tab->setSort(QStringLiteral("id"), db::SortDirection::Descending);

    // In flight, not settled. This is the assertion the fix exists for.
    QVERIFY2(tab->rowsLoaded() > 0, "the grid was emptied while the next page was still loading");

    QVERIFY(settle(tab, refreshed, 2));
    QCOMPARE(grid->columnWidth(1), 275);
    QVERIFY(tab->rowsLoaded() > 0);
}

void TestBrowse::aFilterChipTakesItsOwnFilterOff() {
    // The chip's close button removes the chip, which means the bar is rebuilt
    // while Qt is still inside that button's click. Deleting it there rather
    // than deferring is a use-after-free, and the crash is on the way *out* of
    // the click -- so the assertion that matters is that this test finishes.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    tab->setColumnFilter(db::ColumnFilter{.column = QStringLiteral("country"),
                                          .op = db::FilterOperator::Equals,
                                          .value = QStringLiteral("PL")});
    QVERIFY(settle(tab, refreshed, 2));

    auto* close = tab->findChild<QToolButton*>(QStringLiteral("filterChipClose"));
    QVERIFY2(close != nullptr, "an active filter should be shown as a chip you can take off");
    close->click();

    QVERIFY(tab->query().filters.isEmpty());
    QVERIFY(settle(tab, refreshed, 3));
    QVERIFY(tab->findChild<QToolButton*>(QStringLiteral("filterChipClose")) == nullptr);
}

void TestBrowse::aFilterNarrowsTheRowsAndTheTotal() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));
    const long long everything = tab->totalRows();
    QVERIFY(everything > 0);

    tab->addFilter(db::ColumnFilter{.column = QStringLiteral("email"),
                                    .op = db::FilterOperator::StartsWith,
                                    .value = QStringLiteral("user1")});
    QVERIFY(settle(tab, refreshed, 2));

    // The total has to follow the filter. A count of the whole table beside a
    // filtered page is the paging footer lying about where you are.
    QVERIFY2(tab->totalRows() > 0, "the filter matched nothing, so it proves nothing");
    QVERIFY2(tab->totalRows() < everything,
             qPrintable(QStringLiteral("filtered total %1 is not below %2")
                            .arg(tab->totalRows())
                            .arg(everything)));

    tab->clearFilters();
    QVERIFY(settle(tab, refreshed, 3));
    QCOMPARE(tab->totalRows(), everything);
}

void TestBrowse::filteringReturnsToTheFirstPage() {
    // Staying on page 4 of a result that no longer has four pages shows an
    // empty grid, which reads as "the filter matched nothing".
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    // 2,000 rows: four pages of 500.
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("order"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    tab->nextPage();
    QVERIFY(settle(tab, refreshed, 2));
    tab->nextPage();
    QVERIFY(tab->query().offset > 0);
    QTRY_VERIFY_WITH_TIMEOUT(tab->rowsLoaded() > 0, 20000);

    tab->addFilter(db::ColumnFilter{.column = QStringLiteral("customer_id"),
                                    .op = db::FilterOperator::LessThan,
                                    .value = QStringLiteral("250")});
    QCOMPARE(tab->query().offset, 0);
    QTRY_VERIFY_WITH_TIMEOUT(tab->rowsLoaded() > 0 && tab->totalRows() >= 0, 20000);
}

void TestBrowse::pagingWalksTheTableAndStopsAtTheEnds() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("order"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));
    QCOMPARE(tab->query().offset, 0);

    // Already at the beginning: going back is a no-op rather than a negative
    // offset, which is a syntax error rather than a page.
    tab->previousPage();
    QCOMPARE(tab->query().offset, 0);

    tab->nextPage();
    QCOMPARE(tab->query().offset, 500);
    QVERIFY(settle(tab, refreshed, 2));
    QCOMPARE(tab->rowsLoaded(), 500);

    tab->previousPage();
    QCOMPARE(tab->query().offset, 0);
    QVERIFY(settle(tab, refreshed, 3));
}

void TestBrowse::noPageSizeBelowFiveHundredIsOffered() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    const auto offered = [](ui::TableTab* tab) {
        auto* box = tab->findChild<QComboBox*>(QStringLiteral("browsePageSize"));
        QList<QPair<QString, int>> items;
        if (box != nullptr) {
            for (int i = 0; i < box->count(); ++i) {
                items.append({box->itemText(i), box->itemData(i).toInt()});
            }
        }
        return items;
    };
    // "All" on a table smaller than the floor names the table's size, but
    // what it asks for is still a page of the floor's: no entry sends less.
    const auto noneBelowTheFloor = [](const QList<QPair<QString, int>>& items) {
        return !items.isEmpty() && std::all_of(items.begin(), items.end(), [](const auto& item) {
            return item.second >= 500;
        });
    };

    // 2,000 rows: the steps up to the total, then all of it.
    ui::TableTab* orders =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("order"));
    QSignalSpy ordersRefreshed(orders, &ui::TableTab::refreshed);
    QVERIFY(settle(orders, ordersRefreshed, 1));
    QTRY_VERIFY_WITH_TIMEOUT(orders->totalRows() >= 0, 20000);
    const auto orderSizes = offered(orders);
    QVERIFY(noneBelowTheFloor(orderSizes));
    QCOMPARE(orderSizes.first().second, 500);
    QVERIFY(orderSizes.last().first.startsWith(QStringLiteral("All ")));
    QCOMPARE(orderSizes.last().second, 2000);

    // A smaller page cannot be asked for, even from code, so the box never
    // grows a custom entry below the floor.
    orders->setPageSize(10);
    QCOMPARE(orders->query().limit, 500);
    QVERIFY(noneBelowTheFloor(offered(orders)));

    // 200 rows, fewer than the floor: "All" is still offered, by name.
    ui::TableTab* products =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("product"));
    QSignalSpy productsRefreshed(products, &ui::TableTab::refreshed);
    QVERIFY(settle(products, productsRefreshed, 1));
    QTRY_VERIFY_WITH_TIMEOUT(products->totalRows() >= 0, 20000);
    const auto productSizes = offered(products);
    QVERIFY(noneBelowTheFloor(productSizes));
    QCOMPARE(productSizes.size(), 1);
    QCOMPARE(productSizes.first().first, QStringLiteral("All 200 rows"));
    QCOMPARE(productSizes.first().second, 500);
    QCOMPARE(products->rowsLoaded(), 200);
}

void TestBrowse::aValueThatLooksLikeSqlIsJustAValue() {
    // The filter box is user input on a path that composes SQL. The value is
    // bound, so this matches nothing and destroys nothing.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));
    const long long everything = tab->totalRows();

    tab->addFilter(db::ColumnFilter{.column = QStringLiteral("email"),
                                    .op = db::FilterOperator::Equals,
                                    .value = QStringLiteral("x'; DROP TABLE app.customer; --")});
    QVERIFY(settle(tab, refreshed, 2));
    QCOMPARE(tab->totalRows(), 0LL);
    QCOMPARE(tab->rowsLoaded(), 0);

    // And the table is still there.
    tab->clearFilters();
    QVERIFY(settle(tab, refreshed, 3));
    QCOMPARE(tab->totalRows(), everything);
}

void TestBrowse::aForeignKeyCanBeFollowedToTheRowItReferences() {
    // The point of the feature: a customer_id in app.order is a number until
    // you can get from it to the customer.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* orders =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("order"));
    QVERIFY(orders != nullptr);
    QSignalSpy refreshed(orders, &ui::TableTab::refreshed);
    QVERIFY(settle(orders, refreshed, 1));
    QVERIFY(orders->rowsLoaded() > 0);

    // The foreign-key catalog query is separate from the refresh pair, so it
    // is waited for on its own rather than assumed to have landed.
    QTRY_VERIFY_WITH_TIMEOUT(!orders->foreignKeys().isEmpty(), 20000);

    const QList<app::ForeignKeyInfo> keys = orders->foreignKeys();
    QVERIFY2(!keys.isEmpty(), "app.order should have a foreign key in the fixture");

    const std::optional<app::ForeignKeyInfo> followable =
        app::followableKeyFor(keys, QStringLiteral("customer_id"));
    QVERIFY2(followable.has_value(), "customer_id should be a single-column foreign key");
    QCOMPARE(followable->referencedRelation, QStringLiteral("customer"));

    // Following it opens a tab on the referenced relation, filtered to the
    // referenced row.
    const int before = window.tabCount();
    emit orders->followRequested(followable->referencedSchema,
                                 followable->referencedRelation,
                                 db::ColumnFilter{.column = followable->referencedColumn,
                                                  .op = db::FilterOperator::Equals,
                                                  .value = QStringLiteral("1")});
    QCOMPARE(window.tabCount(), before + 1);

    auto* opened = qobject_cast<ui::TableTab*>(window.tabAtIndex(window.tabCount() - 1));
    QVERIFY(opened != nullptr);
    QCOMPARE(opened->query().relation, QStringLiteral("customer"));
    QCOMPARE(opened->query().filters.size(), 1);
    QCOMPARE(opened->query().filters.first().column, followable->referencedColumn);

    QSignalSpy openedRefreshed(opened, &ui::TableTab::refreshed);
    QVERIFY(settle(opened, openedRefreshed, 1));
    // Exactly the row it references, not a page of them.
    QCOMPARE(opened->totalRows(), 1LL);
}

void TestBrowse::aCompositeKeyIsNotOfferedAsFollowable() {
    // Following one column of a two-column key matches on half a key, which
    // is a different row. Better to offer nothing than the wrong row.
    const QList<app::ForeignKeyInfo> composite = {
        app::ForeignKeyInfo{.constraintName = QStringLiteral("two_col"),
                            .column = QStringLiteral("a"),
                            .referencedSchema = QStringLiteral("app"),
                            .referencedRelation = QStringLiteral("other"),
                            .referencedColumn = QStringLiteral("x"),
                            .position = 1},
        app::ForeignKeyInfo{.constraintName = QStringLiteral("two_col"),
                            .column = QStringLiteral("b"),
                            .referencedSchema = QStringLiteral("app"),
                            .referencedRelation = QStringLiteral("other"),
                            .referencedColumn = QStringLiteral("y"),
                            .position = 2}};
    QVERIFY(!app::followableKeyFor(composite, QStringLiteral("a")).has_value());
    QVERIFY(!app::followableKeyFor(composite, QStringLiteral("b")).has_value());

    // A single-column key beside it is still followable.
    QList<app::ForeignKeyInfo> mixed = composite;
    mixed.append(app::ForeignKeyInfo{.constraintName = QStringLiteral("one_col"),
                                     .column = QStringLiteral("c"),
                                     .referencedSchema = QStringLiteral("app"),
                                     .referencedRelation = QStringLiteral("other"),
                                     .referencedColumn = QStringLiteral("z"),
                                     .position = 1});
    QVERIFY(app::followableKeyFor(mixed, QStringLiteral("c")).has_value());

    // And a column carrying two separate constraints is ambiguous, so no.
    const QList<app::ForeignKeyInfo> ambiguous = {
        app::ForeignKeyInfo{.constraintName = QStringLiteral("first"),
                            .column = QStringLiteral("a"),
                            .referencedSchema = QStringLiteral("app"),
                            .referencedRelation = QStringLiteral("one"),
                            .referencedColumn = QStringLiteral("x"),
                            .position = 1},
        app::ForeignKeyInfo{.constraintName = QStringLiteral("second"),
                            .column = QStringLiteral("a"),
                            .referencedSchema = QStringLiteral("app"),
                            .referencedRelation = QStringLiteral("two"),
                            .referencedColumn = QStringLiteral("y"),
                            .position = 1}};
    QVERIFY(!app::followableKeyFor(ambiguous, QStringLiteral("a")).has_value());
}

void TestBrowse::theServersDatabasesCanBeListed() {
    // A server hosts many databases and a connection reaches one of them.
    // Listing the rest is what lets the user open another without retyping the
    // server details.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QList<db::ResultChunkPtr> chunks;
    QSignalSpy finished(connection, &app::Connection::resultFinished);
    const quint64 id = connection->requestDatabases();
    QObject::connect(connection,
                     &app::Connection::rowsChunk,
                     this,
                     [&chunks, id](quint64 chunkId, const db::ResultChunkPtr& chunk) {
                         if (chunkId == id) {
                             chunks.append(chunk);
                         }
                     });
    // By id, not by count: a connection also finishes its own catalog
    // queries, so "the first result" is whichever landed first.
    QVERIFY(test::waitForResult(finished, id) >= 0);

    const QList<app::DatabaseInfo> databases = app::parseDatabases(chunks);
    QVERIFY2(!databases.isEmpty(), "the server should report at least one database");

    // The one we are connected to is in the list, and templates are not.
    bool sawOurs = false;
    for (const app::DatabaseInfo& database : databases) {
        QVERIFY2(
            !database.isTemplate,
            qPrintable(
                QStringLiteral("%1 is a template and should not be offered").arg(database.name)));
        QVERIFY(!database.owner.isEmpty());
        if (database.name == connection->config().database) {
            sawOurs = true;
        }
    }
    QVERIFY2(sawOurs, "the connected database was missing from the list");
}

void TestBrowse::aTableWithAPrimaryKeyBecomesEditable() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    // The identity arrives with the column catalog query, separately from the
    // page, so it is waited for rather than assumed.
    QTRY_VERIFY_WITH_TIMEOUT(!tab->identityColumns().isEmpty(), 20000);
    QCOMPARE(tab->identityColumns(), QStringList{QStringLiteral("id")});
}

void TestBrowse::anEditIsQueuedThenAppliedAndVisibleAfterwards() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    // A table of its own, because this one writes.
    QSignalSpy setup(connection, &app::Connection::resultFinished);
    const QString ddl = QStringLiteral(
        "CREATE TABLE IF NOT EXISTS app.browse_edit (id int PRIMARY KEY, note text)");
    core::QuerySourceSpan span;
    span.submittedText = ddl;
    span.editorLengthUtf16 = static_cast<int>(ddl.size());
    connection->execute(ddl, span);
    QVERIFY(test::waitForCount(setup, 1, 20000));

    const QString seed = QStringLiteral("INSERT INTO app.browse_edit VALUES (1,'before') "
                                        "ON CONFLICT (id) DO UPDATE SET note = 'before'");
    span.submittedText = seed;
    span.editorLengthUtf16 = static_cast<int>(seed.size());
    connection->execute(seed, span);
    QVERIFY(test::waitForCount(setup, 2, 20000));

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("browse_edit"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));
    QTRY_VERIFY_WITH_TIMEOUT(!tab->identityColumns().isEmpty(), 20000);

    auto* grid = tab->findChild<QTableView*>();
    QVERIFY(grid != nullptr);
    QAbstractItemModel* model = grid->model();
    QVERIFY(model->rowCount() > 0);

    // Column 1 is `note`; editing it queues rather than writing.
    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("after"), Qt::EditRole));
    QCOMPARE(tab->pendingEditCount(), 1);
    QCOMPARE(model->index(0, 1).data(Qt::DisplayRole).toString(), QStringLiteral("after"));

    QSignalSpy applied(connection, &app::Connection::editsApplied);
    tab->applyPendingEdits();
    QVERIFY(test::waitForCount(applied, 1, 20000));
    QCOMPARE(applied.at(0).at(0).toInt(), 1);

    // The queue is empty and the grid re-read the row from the server.
    QTRY_COMPARE_WITH_TIMEOUT(tab->pendingEditCount(), 0, 20000);
    QTRY_COMPARE_WITH_TIMEOUT(
        model->index(0, 1).data(Qt::DisplayRole).toString(), QStringLiteral("after"), 20000);

    const QString cleanup = QStringLiteral("DROP TABLE IF EXISTS app.browse_edit");
    span.submittedText = cleanup;
    span.editorLengthUtf16 = static_cast<int>(cleanup.size());
    connection->execute(cleanup, span);
}

void TestBrowse::aReadOnlyConnectionIsNotEditable() {
    // The server would refuse the write anyway. Offering an editable cell that
    // cannot be saved is a promise the connection has already declined.
    ui::MainWindow window;
    db::ConnectionConfig config = test::configFromDsn();
    config.name = QStringLiteral("read only");
    config.readOnly = true;

    app::Connection* connection = window.addConnection(config, test::passwordFromDsn());
    QSignalSpy opened(connection, &app::Connection::opened);
    QVERIFY(test::waitForCount(opened, 1, 15000));

    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));
    QTRY_VERIFY_WITH_TIMEOUT(!tab->identityColumns().isEmpty(), 20000);

    auto* grid = tab->findChild<QTableView*>();
    QVERIFY(grid != nullptr);
    QVERIFY2(!grid->model()->flags(grid->model()->index(0, 1)).testFlag(Qt::ItemIsEditable),
             "a read-only connection offered an editable cell");
}

void TestBrowse::aBrowseHeaderShowsTypesAndKeysFromItsOwnTable() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.browse_header"));
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.browse_header_parent"));
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE TABLE app.browse_header_parent (id int PRIMARY KEY)"))
                 .error.isError());
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE TABLE app.browse_header ("
                                "  id bigint PRIMARY KEY,"
                                "  parent_id int REFERENCES app.browse_header_parent(id),"
                                "  code text UNIQUE,"
                                "  seen timestamptz)"))
                 .error.isError());

    const int queriesBefore = connection->columnFactQueryCount();
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("browse_header"));
    QVERIFY(tab != nullptr);
    QSignalSpy refreshed(tab, &ui::TableTab::refreshed);
    QVERIFY(settle(tab, refreshed, 1));

    ui::ResultTableModel* model = tab->resultModel();
    const auto header = [model](int column, int role) {
        return model->headerData(column, Qt::Horizontal, role);
    };
    QTRY_VERIFY_WITH_TIMEOUT(header(1, ui::ResultTableModel::kColumnKeyRole).toInt() ==
                                     static_cast<int>(app::KeyMark::Foreign) &&
                                 header(0, ui::ResultTableModel::kColumnTypeRole).isValid(),
                             20000);

    QCOMPARE(header(0, ui::ResultTableModel::kColumnTypeRole).toString(), QStringLiteral("bigint"));
    QCOMPARE(header(0, ui::ResultTableModel::kColumnKeyRole).toInt(),
             static_cast<int>(app::KeyMark::Primary));
    QCOMPARE(header(1, Qt::ToolTipRole).toString(),
             ui::escapeForTooltip(
                 QStringLiteral("integer \u00b7 foreign key \u2192 app.browse_header_parent(id)")));
    QCOMPARE(header(2, ui::ResultTableModel::kColumnKeyRole).toInt(),
             static_cast<int>(app::KeyMark::Unique));
    QCOMPARE(header(3, ui::ResultTableModel::kColumnTypeRole).toString(),
             QStringLiteral("timestamp with time zone"));
    QCOMPARE(header(3, ui::ResultTableModel::kColumnKeyRole).toInt(),
             static_cast<int>(app::KeyMark::None));

    // From the column list and foreign keys the tab loads anyway: the
    // console's catalog lookup is never asked.
    QCOMPARE(connection->columnFactQueryCount(), queriesBefore);

    // Another page is a new result with the same columns: the headers come
    // back from what the tab already holds, and the tab asks for nothing but
    // the page and its count -- not the columns or the foreign keys again,
    // even for a table that has no foreign keys at all.
    QVERIFY(!run(*connection,
                 QStringLiteral("INSERT INTO app.browse_header_parent "
                                "SELECT g FROM generate_series(1, 600) AS g"))
                 .error.isError());
    // 600 rows: a second page at the smallest page size there is.
    ui::TableTab* parent = window.addTableTab(
        connection, QStringLiteral("app"), QStringLiteral("browse_header_parent"));
    QSignalSpy parentRefreshed(parent, &ui::TableTab::refreshed);
    QVERIFY(settle(parent, parentRefreshed, 1));
    ui::ResultTableModel* parentModel = parent->resultModel();
    QTRY_VERIFY_WITH_TIMEOUT(
        parentModel->headerData(0, Qt::Horizontal, ui::ResultTableModel::kColumnKeyRole).toInt() ==
            static_cast<int>(app::KeyMark::Primary),
        20000);
    QTest::qWait(200); // Anything still in flight from the first pages lands here.

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    parent->nextPage();
    QVERIFY(settle(parent, parentRefreshed, 2));
    QTest::qWait(300);
    QCOMPARE(finished.count(), 2);
    QCOMPARE(parentModel->headerData(0, Qt::Horizontal, ui::ResultTableModel::kColumnTypeRole)
                 .toString(),
             QStringLiteral("integer"));
    QCOMPARE(connection->columnFactQueryCount(), queriesBefore);

    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.browse_header"));
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.browse_header_parent"));
}

int main(int argc, char** argv) {
    if (!bazashi::test::hasPostgres()) {
        return 77;
    }
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestBrowse testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_browse.moc"
