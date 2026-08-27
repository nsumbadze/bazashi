// SPDX-License-Identifier: GPL-3.0-or-later
//
// The whole path in one test: a real connection, a real editor, a real
// keystroke, a real query, real rows in a real grid. Everything below it is
// covered in isolation elsewhere; this is the check that the pieces are
// actually wired to each other.

#include <QApplication>
#include <QLabel>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTest>

#include "../integration/PgTestFixture.h"
#include "app/Connection.h"
#include "core/Error.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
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
    void productionConnectionsAreVisiblyMarked();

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
    QVERIFY(test::waitForCount(finished, 1, 20000));

    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();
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

    QVERIFY(test::waitForCount(finished, 1, 20000));
    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();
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
    QVERIFY(test::waitForCount(finished, 1, 20000));

    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();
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

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);
    QVERIFY(test::waitForCount(finished, 1, 20000));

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

    QSignalSpy finished(connection, &app::Connection::resultFinished);
    QTest::keyClick(tab->editor(), Qt::Key_Return, Qt::ControlModifier);

    QTest::qWait(200);
    QCOMPARE(finished.count(), 0);
    QVERIFY(!tab->isRunning());

    // The message is on the status strip, which is a child of the tab.
    bool foundAdvice = false;
    for (const QLabel* label : tab->findChildren<QLabel*>()) {
        if (label->text().contains(QStringLiteral("select the text to run"))) {
            foundAdvice = true;
        }
    }
    QVERIFY2(foundAdvice, "an empty run must explain what to do instead of failing silently");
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
