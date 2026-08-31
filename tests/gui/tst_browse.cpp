// SPDX-License-Identifier: GPL-3.0-or-later
//
// Browsing a table without writing SQL, against a real database.
//
// The unit tests cover what SQL gets composed. These cover what the user
// actually does: click a table, sort it, filter it, page through it -- and the
// two places that go wrong in a paged view, which are staying on a page that
// no longer exists and reporting a total that belongs to a different filter.

#include <QApplication>
#include <QSignalSpy>
#include <QTest>

#include "../integration/PgTestFixture.h"
#include "app/Connection.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"
#include "ui/TableTab.h"

using namespace bazashi;

class TestBrowse : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aTableOpensWithItsFirstPage();
    void clickingAColumnSortsOnTheServerAndThirdClickClears();
    void aFilterNarrowsTheRowsAndTheTotal();
    void filteringReturnsToTheFirstPage();
    void pagingWalksTheTableAndStopsAtTheEnds();
    void aValueThatLooksLikeSqlIsJustAValue();

private:
    [[nodiscard]] app::Connection* open(ui::MainWindow& window);
    /// Waits until the tab has finished loading a page.
    [[nodiscard]] static bool settle(ui::TableTab* tab, app::Connection* connection, int count);
};

void TestBrowse::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

app::Connection* TestBrowse::open(ui::MainWindow& window) {
    db::ConnectionConfig config = test::configFromDsn();
    config.name = QStringLiteral("browse");
    app::Connection* connection = window.addConnection(config, test::passwordFromDsn());
    QSignalSpy opened(connection, &app::Connection::opened);
    return test::waitForCount(opened, 1, 15000) ? connection : nullptr;
}

bool TestBrowse::settle(ui::TableTab* tab, app::Connection* connection, int count) {
    // Both statements have to land: the page and the count. Waiting only for
    // the page would read a total from the previous query.
    QSignalSpy finished(connection, &app::Connection::resultFinished);
    if (!test::waitForCount(finished, count, 20000)) {
        return false;
    }
    return tab->totalRows() >= 0;
}

void TestBrowse::aTableOpensWithItsFirstPage() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QVERIFY(tab != nullptr);
    QVERIFY(test::waitForCount(finished, 2, 20000));

    QCOMPARE(tab->query().schema, QStringLiteral("app"));
    QCOMPARE(tab->query().relation, QStringLiteral("customer"));
    QVERIFY2(tab->rowsLoaded() > 0, "no rows came back");
    // Bounded: the page is a page, not the table.
    QVERIFY(tab->rowsLoaded() <= tab->query().limit);
    QVERIFY2(tab->totalRows() > tab->rowsLoaded(),
             "the total should exceed one page of this fixture");
}

void TestBrowse::clickingAColumnSortsOnTheServerAndThirdClickClears() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QVERIFY(test::waitForCount(finished, 2, 20000));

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

    QVERIFY(test::waitForCount(finished, 8, 20000));
    QVERIFY2(tab->rowsLoaded() > 0, "sorting lost the rows");
}

void TestBrowse::aFilterNarrowsTheRowsAndTheTotal() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QVERIFY(test::waitForCount(finished, 2, 20000));
    const long long everything = tab->totalRows();
    QVERIFY(everything > 0);

    tab->addFilter(db::ColumnFilter{.column = QStringLiteral("email"),
                                    .op = db::FilterOperator::StartsWith,
                                    .value = QStringLiteral("user1")});
    QVERIFY(test::waitForCount(finished, 4, 20000));

    // The total has to follow the filter. A count of the whole table beside a
    // filtered page is the paging footer lying about where you are.
    QVERIFY2(tab->totalRows() > 0, "the filter matched nothing, so it proves nothing");
    QVERIFY2(tab->totalRows() < everything,
             qPrintable(QStringLiteral("filtered total %1 is not below %2")
                            .arg(tab->totalRows())
                            .arg(everything)));

    tab->clearFilters();
    QVERIFY(test::waitForCount(finished, 6, 20000));
    QCOMPARE(tab->totalRows(), everything);
}

void TestBrowse::filteringReturnsToTheFirstPage() {
    // Staying on page 4 of a result that no longer has four pages shows an
    // empty grid, which reads as "the filter matched nothing".
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QVERIFY(test::waitForCount(finished, 2, 20000));

    tab->setPageSize(10);
    QVERIFY(test::waitForCount(finished, 4, 20000));
    tab->nextPage();
    tab->nextPage();
    QVERIFY(tab->query().offset > 0);
    QVERIFY(test::waitForCount(finished, 8, 20000));

    tab->addFilter(db::ColumnFilter{.column = QStringLiteral("email"),
                                    .op = db::FilterOperator::Contains,
                                    .value = QStringLiteral("example.com")});
    QCOMPARE(tab->query().offset, 0);
    QVERIFY(test::waitForCount(finished, 10, 20000));
    QVERIFY(tab->rowsLoaded() > 0);
}

void TestBrowse::pagingWalksTheTableAndStopsAtTheEnds() {
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QVERIFY(test::waitForCount(finished, 2, 20000));

    tab->setPageSize(25);
    QVERIFY(test::waitForCount(finished, 4, 20000));
    QCOMPARE(tab->query().offset, 0);

    // Already at the beginning: going back is a no-op rather than a negative
    // offset, which is a syntax error rather than a page.
    tab->previousPage();
    QCOMPARE(tab->query().offset, 0);

    tab->nextPage();
    QCOMPARE(tab->query().offset, 25);
    QVERIFY(test::waitForCount(finished, 6, 20000));
    QCOMPARE(tab->rowsLoaded(), 25);

    tab->previousPage();
    QCOMPARE(tab->query().offset, 0);
    QVERIFY(test::waitForCount(finished, 8, 20000));
}

void TestBrowse::aValueThatLooksLikeSqlIsJustAValue() {
    // The filter box is user input on a path that composes SQL. The value is
    // bound, so this matches nothing and destroys nothing.
    ui::MainWindow window;
    app::Connection* connection = open(window);
    QVERIFY(connection != nullptr);

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    ui::TableTab* tab =
        window.addTableTab(connection, QStringLiteral("app"), QStringLiteral("customer"));
    QVERIFY(test::waitForCount(finished, 2, 20000));
    const long long everything = tab->totalRows();

    tab->addFilter(db::ColumnFilter{.column = QStringLiteral("email"),
                                    .op = db::FilterOperator::Equals,
                                    .value = QStringLiteral("x'; DROP TABLE app.customer; --")});
    QVERIFY(test::waitForCount(finished, 4, 20000));
    QCOMPARE(tab->totalRows(), 0LL);
    QCOMPARE(tab->rowsLoaded(), 0);

    // And the table is still there.
    tab->clearFilters();
    QVERIFY(test::waitForCount(finished, 6, 20000));
    QCOMPARE(tab->totalRows(), everything);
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
