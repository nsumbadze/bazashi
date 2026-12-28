// SPDX-License-Identifier: GPL-3.0-or-later
//
// The whole path in one test: a real connection, a real editor, a real
// keystroke, a real query, real rows in a real grid. Everything below it is
// covered in isolation elsewhere; this is the check that the pieces are
// actually wired to each other.

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTest>
#include <QToolButton>

#include "../integration/PgTestFixture.h"
#include "app/ColumnFacts.h"
#include "app/Connection.h"
#include "app/SafetyPolicy.h"
#include "core/Error.h"
#include "support/TestSupport.h"
#include "ui/ExportRunner.h"
#include "ui/GridHeader.h"
#include "ui/MainWindow.h"
#include "ui/PlainText.h"
#include "ui/PlanView.h"
#include "ui/QueryTab.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/SqlEditor.h"
#include "ui/Theme.h"

using namespace bazashi;

class TestVerticalPath : public QObject {
    Q_OBJECT

private slots:
    void init();

    void ctrlReturnRunsTheStatementUnderTheCursor();
    void escapeCancelsARunningStatement();
    void aSyntaxErrorPutsTheCaretOnTheOffendingToken();
    void selectionWinsOverTheStatementUnderTheCursor();
    void runningWithNoStatementSaysWhatToDo();
    void aSelectionOfSeveralStatementsRunsEachInItsOwnTab();
    void aFailingStatementStopsTheRestOfTheRun();
    void aLargeResultArrivesAPageAtATime();
    void theResultRowOffersExport();
    void productionConnectionsAreVisiblyMarked();
    void anOpenTransactionIsVisibleOnEveryTabOfItsConnection();
    void explainShowsAPlanInsteadOfTheGrid();
    void explainAnalyzeOnAWriteAsksFirst();
    void aStatementThatRanIsRememberedAndFormattable();
    void eachResultHeaderShowsItsTypeAndKeys();

private:
    [[nodiscard]] app::Connection* openConnection(ui::MainWindow& window,
                                                  db::Environment environment);
};

void TestVerticalPath::init() {
    // Targeted rather than blanket: the offscreen platform plugin emits
    // "does not support propagateSizeHints()", which is a limitation of the
    // test platform and not a defect. What must never be tolerated is a
    // QObject thread-affinity or lifetime warning.
    QTest::failOnWarning(QRegularExpression(
        QStringLiteral("QObject::|Timers cannot be started|cannot be moved|different thread")));
}

app::Connection* TestVerticalPath::openConnection(ui::MainWindow& window,
                                                  db::Environment environment) {
    db::ConnectionConfig config = test::configFromDsn();
    config.name = QStringLiteral("test");
    config.environment = environment;

    app::Connection* connection = window.addConnection(config, test::passwordFromDsn());
    QSignalSpy opened(connection, &app::Connection::opened);
    if (!test::waitForCount(opened, 1, 15000)) {
        return nullptr;
    }
    return connection;
}

void TestVerticalPath::ctrlReturnRunsTheStatementUnderTheCursor() {
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    QVERIFY(tab != nullptr);
    tab->setText(QStringLiteral("SELECT 1;\nSELECT email FROM app.customer ORDER BY id LIMIT 3;"));
    // Caret inside the second statement.
    tab->setCursorPosition(30);

    QSignalSpy finished(connection, &app::Connection::resultFinished);

    // The actual keystroke, through the editor, not a direct call to run().
    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);
    // The tab's own execution: a connection also finishes catalog queries of
    // its own, so counting results would take whichever landed first.
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QVERIFY(!finished.isEmpty());

    const auto summary = finished.at(finished.size() - 1).at(1).value<db::CommandSummary>();
    QVERIFY2(summary.state == db::ResultState::Complete,
             qPrintable(summary.error.toDisplayString()));

    auto* view = tab->findChild<QTableView*>();
    QVERIFY(view != nullptr);
    QCOMPARE(view->model()->rowCount(), 3);
    QCOMPARE(view->model()->headerData(0, Qt::Horizontal, Qt::DisplayRole).toString(),
             QStringLiteral("email"));
    QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("user1@example.com"));
}

void TestVerticalPath::escapeCancelsARunningStatement() {
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    tab->setText(QStringLiteral("SELECT pg_sleep(30)"));

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);
    QVERIFY(tab->isRunning());

    QTest::qWait(300);
    QTest::keyClick(tab->editor(), Qt::Key_Escape);

    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QVERIFY(!finished.isEmpty());
    const auto summary = finished.at(finished.size() - 1).at(1).value<db::CommandSummary>();
    QCOMPARE(summary.state, db::ResultState::Cancelled);
    // From the server, not from the client giving up on the result.
    QCOMPARE(summary.error.sqlState(), QStringLiteral("57014"));
    QVERIFY(!tab->isRunning());
}

void TestVerticalPath::aSyntaxErrorPutsTheCaretOnTheOffendingToken() {
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    const QString sql = QStringLiteral("SELECT 'Привет 🐘' AS greeting, notacolumn");
    tab->setText(sql);
    tab->setCursorPosition(0);

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QVERIFY(!finished.isEmpty());

    const auto summary = finished.at(finished.size() - 1).at(1).value<db::CommandSummary>();
    QCOMPARE(summary.state, db::ResultState::Failed);
    QCOMPARE(summary.error.sqlState(), QStringLiteral("42703"));

    // The caret ends up on the token, not near it -- which only works because
    // the character/UTF-16 conversion is done properly for the emoji above.
    const int expected = static_cast<int>(sql.indexOf(QStringLiteral("notacolumn")));
    QCOMPARE(tab->cursorPosition(), expected);
}

void TestVerticalPath::selectionWinsOverTheStatementUnderTheCursor() {
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    tab->setText(QStringLiteral("SELECT 111; SELECT 222"));

    // Select just "SELECT 222".
    QTextCursor cursor = tab->editor()->textCursor();
    cursor.setPosition(12);
    cursor.setPosition(22, QTextCursor::KeepAnchor);
    tab->editor()->setTextCursor(cursor);

    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);

    auto* view = tab->findChild<QTableView*>();
    QVERIFY(view != nullptr);
    QCOMPARE(view->model()->index(0, 0).data().toString(), QStringLiteral("222"));
}

void TestVerticalPath::runningWithNoStatementSaysWhatToDo() {
    // An empty editor is an empty state, and empty states have to say what to
    // do next rather than doing nothing silently.
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    tab->setText(QStringLiteral("   \n  -- nothing but a comment\n"));

    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);

    QTest::qWait(200);
    // About the tab, not about the connection: a connection runs catalog
    // queries of its own -- the schema tree's and the completion catalog's --
    // so counting its results would be asserting that nothing else in the
    // application was busy.
    QVERIFY(!tab->isRunning());
    QVERIFY2(tab->resultModel()->columnCount() == 0, "nothing should have been executed");

    // The message is on the status strip, which is a child of the tab.
    bool foundAdvice = false;
    for (const QLabel* label : tab->findChildren<QLabel*>()) {
        if (label->text().contains(QStringLiteral("select the text to run"))) {
            foundAdvice = true;
        }
    }
    QVERIFY2(foundAdvice, "an empty run must explain what to do instead of failing silently");
}

void TestVerticalPath::aSelectionOfSeveralStatementsRunsEachInItsOwnTab() {
    // Selecting two statements and pressing Run used to send both at once, and
    // the server answered "[42601] cannot insert multiple commands into a
    // prepared statement". Now each runs on its own, one after the other, and
    // each result gets a tab.
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    tab->setText(QStringLiteral("SELECT 111 AS a;\n\n-- the second one\n"
                                "SELECT 222 AS b FROM pg_catalog.pg_database LIMIT 1;\n"));
    tab->editor()->selectAll();

    const QSignalSpy finished(tab, &ui::QueryTab::statementFinished);
    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);

    // Each statement is its own execution, and each is in the history.
    QCOMPARE(finished.count(), 2);
    const auto& results = tab->batchResults();
    QCOMPARE(results.size(), 2);
    QCOMPARE(results.at(0).model->index(0, 0).data().toString(), QStringLiteral("111"));
    QCOMPARE(results.at(1).model->index(0, 0).data().toString(), QStringLiteral("222"));
    QCOMPARE(results.at(1).line, 4);

    auto* tabs = tab->findChild<QTabWidget*>(QStringLiteral("resultTabs"));
    QVERIFY(tabs != nullptr);
    QVERIFY(!tabs->isHidden());
    QCOMPARE(tabs->count(), 2);
    // Each tab is named for what its query reads, numbered by its statement;
    // one that reads no table is named by its opening words. The line it
    // starts on and the statement itself are the tooltip.
    QCOMPARE(tabs->tabText(0), QStringLiteral("1 \u00b7 SELECT 111 AS a"));
    QCOMPARE(tabs->tabText(1), QStringLiteral("2 \u00b7 pg_database"));
    QCOMPARE(tabs->tabToolTip(0), QStringLiteral("Line 1\nSELECT 111 AS a"));
    QCOMPARE(tabs->tabToolTip(1),
             QStringLiteral("Line 4\nSELECT 222 AS b FROM pg_catalog.pg_database LIMIT 1"));
    // What the window exports and copies is the tab in front.
    tabs->setCurrentIndex(1);
    QCOMPARE(tab->resultModel(), results.at(1).model);

    // EXPLAIN still takes one statement, and says so.
    tab->editor()->selectAll();
    tab->explain(false);
    bool explained = false;
    for (const QLabel* label : tab->findChildren<QLabel*>()) {
        if (label->text().contains(QStringLiteral("2 statements")) &&
            label->text().contains(QStringLiteral("EXPLAIN takes one"))) {
            explained = true;
        }
    }
    QVERIFY2(explained, "EXPLAIN of two statements must say it takes one");

    // One statement is the old layout: no tabs.
    tab->setText(QStringLiteral("SELECT 333; -- just the one\n"));
    tab->editor()->selectAll();
    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 3, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QVERIFY(tabs->isHidden());
    QVERIFY(tab->batchResults().isEmpty());
    QCOMPARE(tab->resultModel()->index(0, 0).data().toString(), QStringLiteral("333"));
}

void TestVerticalPath::aFailingStatementStopsTheRestOfTheRun() {
    // The first failure ends the run: nothing after it is sent. Proven with a
    // statement that would leave a trace -- a temporary table -- after the
    // failing one, and a check that the table does not exist.
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    tab->setText(QStringLiteral("SELECT 1;\n"
                                "SELECT * FROM bazashi_no_such_table;\n"
                                "CREATE TEMP TABLE bazashi_after_failure (i int);\n"));
    const QSignalSpy finished(tab, &ui::QueryTab::statementFinished);
    tab->runAll();
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QCOMPARE(finished.count(), 2);

    bool explained = false;
    for (const QLabel* label : tab->findChildren<QLabel*>()) {
        if (label->text().contains(QStringLiteral("Statement 2 of 3, on line 2")) &&
            label->text().contains(QStringLiteral("1 statement after it was not sent"))) {
            explained = true;
        }
    }
    QVERIFY2(explained,
             "the status must say which statement failed and that the rest were not sent");

    tab->setText(QStringLiteral("SELECT to_regclass('pg_temp.bazashi_after_failure') IS NULL"));
    tab->run();
    QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 3, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QCOMPARE(tab->resultModel()->index(0, 0).data().toString(), QStringLiteral("t"));
}

void TestVerticalPath::aLargeResultArrivesAPageAtATime() {
    // A plain read is sent with a LIMIT, as DataGrip does, so a large table is
    // a page rather than a memory error, and the pager moves through it.
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    const QSignalSpy finished(tab, &ui::QueryTab::statementFinished);
    const auto runAndWait = [&](const QString& sql) {
        tab->setText(sql);
        tab->run();
        QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    };
    const auto pagerText = [&] {
        for (const QLabel* label : tab->findChildren<QLabel*>(QStringLiteral("browsePaging"))) {
            return label->text();
        }
        return QString();
    };
    auto* pager = tab->findChild<QWidget*>(QStringLiteral("browseHeader"));
    QVERIFY(pager != nullptr);

    runAndWait(QStringLiteral("SELECT g FROM generate_series(1, 1200) AS g ORDER BY g"));
    QCOMPARE(tab->resultModel()->rowCount(), 500);
    QVERIFY(!pager->isHidden());
    QCOMPARE(pagerText(), QStringLiteral("Rows 1\u2013500"));
    // The history keeps what the user wrote, not the LIMIT that was sent.
    QVERIFY(!finished.last().at(0).toString().contains(QStringLiteral("LIMIT")));

    QToolButton* next = nullptr;
    for (QToolButton* button : pager->findChildren<QToolButton*>()) {
        if (button->toolTip() == QStringLiteral("Next page")) {
            next = button;
        }
    }
    // A width the user dragged is theirs: another page of the same result
    // keeps it, rather than dropping every column to the default.
    ui::ResultGrid* grid = nullptr;
    for (ui::ResultGrid* candidate : tab->findChildren<ui::ResultGrid*>()) {
        if (candidate->model() == tab->resultModel()) {
            grid = candidate;
        }
    }
    QVERIFY(grid != nullptr);
    constexpr int kDragged = 287;
    grid->setColumnWidth(0, kDragged);

    QVERIFY(next != nullptr && next->isEnabled());
    next->click();
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QCOMPARE(tab->resultModel()->rowCount(), 500);
    QCOMPARE(tab->resultModel()->index(0, 0).data().toString(), QStringLiteral("501"));
    QCOMPARE(grid->columnWidth(0), kDragged);
    // Another page is not another statement in the history.
    QCOMPARE(finished.count(), 1);

    // "All rows" from where the page starts.
    auto* size = tab->findChild<QComboBox*>(QStringLiteral("consolePageSize"));
    QVERIFY(size != nullptr);
    size->setCurrentIndex(size->findData(qint64{0}));
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QCOMPARE(tab->resultModel()->rowCount(), 700);
    QVERIFY(!next->isEnabled());
    QCOMPARE(grid->columnWidth(0), kDragged);

    // A statement with a LIMIT of its own runs as written, with no pager.
    // Changing the page size loads that page at once; Run waits for it.
    size->setCurrentIndex(size->findData(qint64{500}));
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    runAndWait(QStringLiteral("SELECT g FROM generate_series(1, 1200) AS g LIMIT 3"));
    QCOMPARE(tab->resultModel()->rowCount(), 3);
    // The row stays, for export; the page controls go.
    QVERIFY(!pager->isHidden());
    QVERIFY(size->isHidden());
    QVERIFY(next->isHidden());

    // Inside a transaction the page is the server stopping by itself, not a
    // cancel, so the transaction is still usable afterwards.
    runAndWait(QStringLiteral("BEGIN"));
    runAndWait(QStringLiteral("SELECT g FROM generate_series(1, 1200) AS g"));
    QCOMPARE(tab->resultModel()->rowCount(), 500);
    runAndWait(QStringLiteral("SELECT 42"));
    QCOMPARE(tab->resultModel()->index(0, 0).data().toString(), QStringLiteral("42"));
    runAndWait(QStringLiteral("ROLLBACK"));
}

void TestVerticalPath::theResultRowOffersExport() {
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    // Outside the window, so that a click is only the request: inside it, the
    // window would answer with the export dialog. That half of the route is
    // the one the menu and the shortcut already take.
    ui::QueryTab tab(connection);
    tab.show();
    auto* row = tab.findChild<QWidget*>(QStringLiteral("browseHeader"));
    auto* size = tab.findChild<QComboBox*>(QStringLiteral("consolePageSize"));
    auto* exportOne = tab.findChild<QToolButton*>(QStringLiteral("resultExport"));
    auto* exportAll = tab.findChild<QToolButton*>(QStringLiteral("resultExportAll"));
    QVERIFY(row != nullptr && size != nullptr && exportOne != nullptr && exportAll != nullptr);
    // No page smaller than 500 rows. "All rows" is the 0 entry, and it is
    // the only one under the floor.
    QCOMPARE(size->itemData(size->currentIndex()).toLongLong(), qint64{500});
    for (int i = 0; i < size->count(); ++i) {
        const qint64 rows = size->itemData(i).toLongLong();
        QVERIFY2(rows == 0 || rows >= 500, qPrintable(size->itemText(i)));
    }
    QCOMPARE(size->itemData(size->count() - 1).toLongLong(), qint64{0});
    QVERIFY(exportOne->toolTip().contains(QStringLiteral("Ctrl+Shift+E")));
    QVERIFY(exportAll->toolTip().contains(QStringLiteral("Ctrl+Alt+E")));
    // Nothing has run: nothing to export.
    QVERIFY(!exportOne->isVisible());

    const QSignalSpy requested(&tab, &ui::QueryTab::exportRequested);
    const QSignalSpy requestedAll(&tab, &ui::QueryTab::exportAllRequested);
    const auto runAndWait = [&](const QString& sql) {
        tab.setText(sql);
        tab.runAll();
        QTRY_VERIFY_WITH_TIMEOUT(!tab.isRunning(), 20000);
    };

    // One statement, and one that is not paged: the row is there for export
    // alone, and there is no "all" to export.
    runAndWait(QStringLiteral("SELECT g FROM generate_series(1, 3) AS g LIMIT 3"));
    QVERIFY(row->isVisible());
    QVERIFY(!size->isVisible());
    QVERIFY(exportOne->isVisible());
    QVERIFY(exportOne->isEnabled());
    QVERIFY(!exportAll->isVisible());
    exportOne->click();
    QCOMPARE(requested.count(), 1);

    // A paged result has both on one row.
    runAndWait(QStringLiteral("SELECT g FROM generate_series(1, 3) AS g"));
    QVERIFY(size->isVisible());
    QVERIFY(exportOne->isVisible() && exportOne->isEnabled());

    // A statement without columns has nothing to write.
    runAndWait(QStringLiteral("SET application_name = 'bazashi export buttons'"));
    QVERIFY(!exportOne->isVisible());

    // Several statements: Export all as well, and each asks for its own.
    runAndWait(QStringLiteral("SELECT 1 AS a;\nSELECT 2 AS b;\n"));
    QCOMPARE(tab.batchResults().size(), 2);
    QVERIFY(exportOne->isVisible() && exportOne->isEnabled());
    QVERIFY(exportAll->isVisible() && exportAll->isEnabled());
    exportAll->click();
    QCOMPARE(requestedAll.count(), 1);
    QCOMPARE(requested.count(), 1);

    // While the run is going, Export all waits: what has arrived is not all
    // of it. The first result is in front and can be exported already.
    tab.setText(QStringLiteral("SELECT 1 AS a;\nSELECT pg_sleep(30) AS b;\n"));
    tab.runAll();
    QTRY_VERIFY_WITH_TIMEOUT(exportAll->isVisible(), 20000);
    QVERIFY(tab.isRunning());
    QVERIFY(!exportAll->isEnabled());
    QVERIFY(exportOne->isEnabled());
    exportAll->click();
    QCOMPARE(requestedAll.count(), 1);
    tab.cancel();
    QTRY_VERIFY_WITH_TIMEOUT(!tab.isRunning(), 20000);
    QVERIFY(exportAll->isEnabled());
}

void TestVerticalPath::productionConnectionsAreVisiblyMarked() {
    // Unmistakable before the user types, not after they press Run.
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Production);
    QVERIFY(connection != nullptr);

    window.addQueryTab(connection);

    QVERIFY2(window.windowTitle().contains(QStringLiteral("PRODUCTION")),
             qPrintable(window.windowTitle()));

    auto* tabs = window.findChild<QTabWidget*>();
    QVERIFY(tabs != nullptr);
    QCOMPARE(tabs->tabBar()->tabTextColor(tabs->currentIndex()), ui::Palette::productionAccent());
}

void TestVerticalPath::anOpenTransactionIsVisibleOnEveryTabOfItsConnection() {
    // The claim this defends: transaction state belongs to the connection, and
    // a second tab that did not open the transaction is nonetheless inside it.
    // Showing the indicator only on the tab that typed BEGIN would be the most
    // misleading possible answer.
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* first = window.addQueryTab(connection);
    ui::QueryTab* second = window.addQueryTab(connection);
    QVERIFY(first != nullptr);
    QVERIFY(second != nullptr);

    QVERIFY(!window.commands().isEnabled(QStringLiteral("query.commit")));
    QVERIFY(!window.commands().isEnabled(QStringLiteral("query.rollback")));

    QSignalSpy changed(connection, &app::Connection::transactionStateChanged);
    QSignalSpy finished(connection, &app::Connection::resultFinished);

    // Ctrl+Return runs the *current* tab, whichever editor has focus, so the
    // tab typing BEGIN has to be the one in front.
    window.setCurrentTab(first);
    first->setText(QStringLiteral("BEGIN;"));
    QTest::keyClick(first->editor(), Qt::Key_Return, Qt::ControlModifier);
    QVERIFY2(test::waitForCount(finished, 1, 20000), "BEGIN never ran");
    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();
    QVERIFY2(!summary.error.isError(), qPrintable(summary.error.toDisplayString()));
    QVERIFY(test::waitForCount(changed, 1, 20000));
    QCOMPARE(connection->transactionState(), db::TransactionState::Active);

    // Both status strips say so, including the tab that ran nothing.
    for (ui::QueryTab* tab : {first, second}) {
        bool announced = false;
        for (const QLabel* label : tab->findChildren<QLabel*>()) {
            // isHidden() rather than isVisible(): a tab that is not in front is
            // not visible, and that is exactly the tab this test is about.
            if (!label->isHidden() && label->text().contains(QStringLiteral("IN TRANSACTION"))) {
                announced = true;
                break;
            }
        }
        QVERIFY2(announced, "a tab on this connection does not show the open transaction");
    }

    // And the commands are live from whichever tab is in front.
    window.setCurrentTab(second);
    QVERIFY(window.commands().isEnabled(QStringLiteral("query.commit")));
    QVERIFY(window.commands().isEnabled(QStringLiteral("query.rollback")));

    QVERIFY(window.commands().invoke(QStringLiteral("query.rollback")));
    QVERIFY(test::waitForCount(changed, 2, 20000));
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
    QVERIFY(!window.commands().isEnabled(QStringLiteral("query.commit")));
}

void TestVerticalPath::explainShowsAPlanInsteadOfTheGrid() {
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    tab->setText(QStringLiteral("SELECT * FROM app.customer WHERE id > 0"));
    tab->setCursorPosition(0);

    QVERIFY(window.commands().invoke(QStringLiteral("query.explain")));
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);

    auto* plan = tab->findChild<ui::PlanView*>();
    QVERIFY(plan != nullptr);

    const QStringList rows = plan->rowsForTesting();
    QVERIFY2(!rows.isEmpty(), "an EXPLAIN that returned nothing is an EXPLAIN that failed");
    QVERIFY2(rows.first().contains(QStringLiteral("Scan")), qPrintable(rows.join(u'\n')));
    QVERIFY2(rows.first().contains(QStringLiteral("customer")),
             "the plan should name what it is scanning");

    // The grid gives way rather than sitting there with a stale result beside
    // a fresh plan.
    auto* view = tab->findChild<QTableView*>();
    QVERIFY(view != nullptr);
    QVERIFY(view->isHidden());

    // And running again brings it back.
    QVERIFY(window.commands().invoke(QStringLiteral("query.run")));
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QVERIFY(!view->isHidden());
    QVERIFY(plan->isHidden());
}

void TestVerticalPath::explainAnalyzeOnAWriteAsksFirst() {
    // EXPLAIN ANALYZE DELETE is a DELETE. It goes through the same
    // confirmation as running the statement would, which is the whole reason
    // the wrapped text is what gets evaluated rather than the original.
    ui::MainWindow window;
    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    const app::SafetyDecision decision = app::SafetyPolicy::evaluate(
        connection->config(),
        QStringLiteral("EXPLAIN (FORMAT JSON, VERBOSE false, ANALYZE, BUFFERS)\n"
                       "DELETE FROM app.customer"),
        false);
    QVERIFY2(decision.requiresConfirmation,
             "EXPLAIN ANALYZE on a DELETE must be confirmed like the DELETE it is");

    // While the plain form changes nothing and must not nag.
    const app::SafetyDecision planOnly = app::SafetyPolicy::evaluate(
        connection->config(),
        QStringLiteral("EXPLAIN (FORMAT JSON, VERBOSE false)\nDELETE FROM app.customer"),
        false);
    QVERIFY(!planOnly.requiresConfirmation);
}

void TestVerticalPath::aStatementThatRanIsRememberedAndFormattable() {
    ui::MainWindow window;
    // As the application does before showing the window: without it there is
    // no workspace to record into, and nothing is recorded -- which is the
    // right behaviour and not what this test is about.
    window.restoreWorkspace();
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    tab->setText(QStringLiteral("select id from app.customer where id = 1"));
    tab->setCursorPosition(0);

    // Formatting first: the same statement, laid out, and the command must be
    // reachable rather than only the function.
    QVERIFY(window.commands().invoke(QStringLiteral("query.format")));
    QCOMPARE(tab->text(), QStringLiteral("SELECT id\nFROM app.customer\nWHERE id = 1"));

    QSignalSpy remembered(tab, &ui::QueryTab::statementFinished);
    QVERIFY(window.commands().invoke(QStringLiteral("query.run")));
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);

    QVERIFY2(!remembered.isEmpty(), "a statement that ran must be offered to the history");
    QVERIFY(remembered.at(0).at(0).toString().contains(QStringLiteral("SELECT id")));
    QVERIFY2(remembered.at(0).at(2).toBool(), "it succeeded, and the history should say so");

    // And it is in the workspace, where the browser reads it from.
    const QList<app::HistoryEntry> history = window.workspace().history();
    QVERIFY2(!history.isEmpty(), "the window records what the tab reports");
    QVERIFY(history.first().statement.contains(QStringLiteral("app.customer")));
}

void TestVerticalPath::eachResultHeaderShowsItsTypeAndKeys() {
    ui::MainWindow window;
    window.show();

    app::Connection* connection = openConnection(window, db::Environment::Development);
    QVERIFY(connection != nullptr);

    ui::QueryTab* tab = window.addQueryTab(connection);
    const auto runAndWait = [&](const QString& sql) {
        tab->setText(sql);
        tab->run();
        QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    };
    // The setup goes straight to the connection: through the tab, a DROP
    // would stop to ask, which is the tab doing its job.
    QSignalSpy setupFinished(connection, &app::Connection::resultFinished);
    const auto setUp = [&](const QString& sql) {
        core::QuerySourceSpan span;
        span.submittedText = sql;
        span.editorLengthUtf16 = static_cast<int>(sql.size());
        const quint64 id = connection->execute(sql, span);
        const int at = test::waitForResult(setupFinished, id);
        return at >= 0 && !setupFinished.at(at).at(1).value<db::CommandSummary>().error.isError();
    };
    QVERIFY(setUp(QStringLiteral("DROP TABLE IF EXISTS app.header_facts, app.header_parent")));
    QVERIFY(setUp(QStringLiteral("CREATE TABLE app.header_parent (id int PRIMARY KEY)")));
    QVERIFY(setUp(QStringLiteral("INSERT INTO app.header_parent VALUES (1)")));
    QVERIFY(setUp(QStringLiteral("CREATE TABLE app.header_facts ("
                                 "  id bigint PRIMARY KEY,"
                                 "  parent_id int REFERENCES app.header_parent(id),"
                                 "  code text UNIQUE,"
                                 "  note varchar(32))")));
    // More than a page, so the second page can be shown to ask nothing.
    QVERIFY(setUp(QStringLiteral("INSERT INTO app.header_facts "
                                 "SELECT g, 1, 'c' || g, 'n' FROM generate_series(1, 600) AS g")));

    const int queriesBefore = connection->columnFactQueryCount();
    runAndWait(QStringLiteral("SELECT t.*, 1 + 1 AS two FROM app.header_facts t ORDER BY t.id"));
    ui::ResultTableModel* model = tab->resultModel();
    QCOMPARE(model->columnCount(), 5);
    QCOMPARE(model->rowCount(), 500);

    // The rows are there before the catalog has answered; the headers fill in
    // when it does.
    const auto header = [model](int column, int role) {
        return model->headerData(column, Qt::Horizontal, role);
    };
    QTRY_VERIFY_WITH_TIMEOUT(header(1, ui::ResultTableModel::kColumnKeyRole).toInt() ==
                                     static_cast<int>(app::KeyMark::Foreign) &&
                                 header(4, ui::ResultTableModel::kColumnTypeRole).isValid(),
                             20000);
    // One query for the types, one for the keys of the one table.
    QCOMPARE(connection->columnFactQueryCount(), queriesBefore + 2);

    const QStringList types{QStringLiteral("bigint"),
                            QStringLiteral("integer"),
                            QStringLiteral("text"),
                            QStringLiteral("character varying(32)"),
                            QStringLiteral("integer")};
    const QList<app::KeyMark> keys{app::KeyMark::Primary,
                                   app::KeyMark::Foreign,
                                   app::KeyMark::Unique,
                                   app::KeyMark::None,
                                   // The computed column belongs to no table.
                                   app::KeyMark::None};
    for (int column = 0; column < 5; ++column) {
        QCOMPARE(header(column, ui::ResultTableModel::kColumnTypeRole).toString(),
                 types.at(column));
        QCOMPARE(header(column, ui::ResultTableModel::kColumnKeyRole).toInt(),
                 static_cast<int>(keys.at(column)));
    }
    // The name stays the name: the type is a header role of its own.
    QCOMPARE(header(3, Qt::DisplayRole).toString(), QStringLiteral("note"));

    QCOMPARE(header(0, Qt::ToolTipRole).toString(),
             ui::escapeForTooltip(QStringLiteral("bigint \u00b7 primary key")));
    QCOMPARE(header(1, Qt::ToolTipRole).toString(),
             ui::escapeForTooltip(
                 QStringLiteral("integer \u00b7 foreign key \u2192 app.header_parent(id)")));
    QCOMPARE(header(2, Qt::ToolTipRole).toString(),
             ui::escapeForTooltip(QStringLiteral("text \u00b7 unique")));
    QCOMPARE(header(4, Qt::ToolTipRole).toString(), QStringLiteral("integer"));

    // Every column is at least as wide as its header -- name, mark and type --
    // asks for, short of the cap, whichever of the fit and the catalog won.
    ui::ResultGrid* grid = nullptr;
    for (ui::ResultGrid* candidate : tab->findChildren<ui::ResultGrid*>()) {
        if (candidate->model() == model) {
            grid = candidate;
        }
    }
    QVERIFY(grid != nullptr);
    for (int column = 0; column < 5; ++column) {
        QVERIFY2(grid->columnWidth(column) >=
                     std::min(grid->columnHeader()->sectionSizeHint(column),
                              ui::ResultGrid::kMaxFittedColumnWidth),
                 qPrintable(QStringLiteral("column %1 is %2 px, its header wants %3")
                                .arg(column)
                                .arg(grid->columnWidth(column))
                                .arg(grid->columnHeader()->sectionSizeHint(column))));
    }

    // An export writes the names and nothing else.
    db::ExportOptions options;
    options.format = db::ExportFormat::Csv;
    const ui::TextExport exported = ui::exportResultToText(*model, options);
    QVERIFY2(exported.ok, qPrintable(exported.error));
    QCOMPARE(exported.text.section(QLatin1Char('\n'), 0, 0).trimmed(),
             QStringLiteral("id,parent_id,code,note,two"));

    // Another page of the same result asks the catalog nothing, and keeps its
    // headers.
    auto* pager = tab->findChild<QWidget*>(QStringLiteral("browseHeader"));
    QVERIFY(pager != nullptr);
    QToolButton* next = nullptr;
    for (QToolButton* button : pager->findChildren<QToolButton*>()) {
        if (button->toolTip() == QStringLiteral("Next page")) {
            next = button;
        }
    }
    QVERIFY(next != nullptr && next->isEnabled());
    const int queriesAfterFirstPage = connection->columnFactQueryCount();
    next->click();
    QTRY_VERIFY_WITH_TIMEOUT(!tab->isRunning(), 20000);
    QCOMPARE(model->rowCount(), 100);
    QCOMPARE(model->index(0, 0).data().toString(), QStringLiteral("501"));
    QCOMPARE(connection->columnFactQueryCount(), queriesAfterFirstPage);
    QCOMPARE(header(0, ui::ResultTableModel::kColumnTypeRole).toString(), QStringLiteral("bigint"));
    QCOMPARE(header(1, ui::ResultTableModel::kColumnKeyRole).toInt(),
             static_cast<int>(app::KeyMark::Foreign));

    QVERIFY(setUp(QStringLiteral("DROP TABLE app.header_facts, app.header_parent")));
}

int main(int argc, char** argv) {
    if (!bazashi::test::hasPostgres()) {
        std::fputs("SKIP: BAZASHI_TEST_PG_DSN is not set.\n", stderr);
        return 77;
    }
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestVerticalPath testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_verticalpath.moc"
