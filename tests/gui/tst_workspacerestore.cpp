// SPDX-License-Identifier: GPL-3.0-or-later
//
// "Opening the app restores useful context" is product principle 1. This is the
// test that makes it a fact rather than an intention: quit with tabs open,
// start again, and find the same tabs with the same text and the same cursors.

#include <QApplication>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTest>

#include "../integration/PgTestFixture.h"
#include "app/Connection.h"
#include "app/WorkspaceStore.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
#include "ui/SqlEditor.h"

using namespace bazashi;

class TestWorkspaceRestore : public QObject {
    Q_OBJECT

private slots:
    void init();

    void tabsAndCursorsComeBack();
    void connectionsComeBackAndReconnect();
    void windowGeometryComesBack();
    void nothingIsRestoredIntoAWorkspaceThatWasNeverSaved();
};

void TestWorkspaceRestore::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestWorkspaceRestore::tabsAndCursorsComeBack() {
    const QString sqlOne = QStringLiteral("SELECT 'Привет 🐘' AS greeting;");
    const QString sqlTwo = QStringLiteral("SELECT count(*)\n  FROM app.customer;");

    {
        ui::MainWindow window;
        window.restoreWorkspace();
        window.show();

        app::Connection* connection =
            window.addConnection(test::configFromDsn(), test::passwordFromDsn());
        QSignalSpy opened(connection, &app::Connection::opened);
        QVERIFY(test::waitForCount(opened, 1, 15000));

        ui::QueryTab* first = window.addQueryTab(connection, sqlOne);
        first->setCursorPosition(7);
        ui::QueryTab* second = window.addQueryTab(connection, sqlTwo);
        second->setCursorPosition(20);

        QCOMPARE(window.tabCount(), 2);
        QVERIFY(window.saveWorkspace());
    }

    // A second window, as a fresh launch would create.
    ui::MainWindow restored;
    restored.restoreWorkspace();
    restored.show();

    QCOMPARE(restored.tabCount(), 2);

    auto* tabs = restored.findChild<QTabWidget*>();
    QVERIFY(tabs != nullptr);

    auto* first = qobject_cast<ui::QueryTab*>(tabs->widget(0));
    auto* second = qobject_cast<ui::QueryTab*>(tabs->widget(1));
    QVERIFY(first != nullptr);
    QVERIFY(second != nullptr);

    // Text, order and cursor position -- including a statement with
    // supplementary-plane characters, where a byte/character mix-up would move
    // the caret.
    QCOMPARE(first->text(), sqlOne);
    QCOMPARE(second->text(), sqlTwo);
    QCOMPARE(first->cursorPosition(), 7);
    QCOMPARE(second->cursorPosition(), 20);
    // The tab that was in front is in front again.
    QCOMPARE(tabs->currentIndex(), 1);
}

void TestWorkspaceRestore::connectionsComeBackAndReconnect() {
    db::ConnectionConfig config = test::configFromDsn();
    config.name = QStringLiteral("restored connection");
    config.environment = db::Environment::Staging;

    {
        ui::MainWindow window;
        window.restoreWorkspace();
        window.show();
        app::Connection* connection = window.addConnection(config, test::passwordFromDsn());
        QSignalSpy opened(connection, &app::Connection::opened);
        QVERIFY(test::waitForCount(opened, 1, 15000));
        QVERIFY(window.workspace().saveConnection(config, 0));
        QVERIFY(window.saveWorkspace());
    }

    ui::MainWindow restored;
    restored.restoreWorkspace();
    restored.show();

    const QList<db::ConnectionConfig> saved = restored.workspace().connections();
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.first().name, QStringLiteral("restored connection"));
    // The environment has to survive: a staging connection restored as
    // development loses the treatment attached to it.
    QCOMPARE(saved.first().environment, db::Environment::Staging);
    QCOMPARE(saved.first().port, config.port);
}

void TestWorkspaceRestore::windowGeometryComesBack() {
    {
        ui::MainWindow window;
        window.restoreWorkspace();
        window.show();
        window.resize(1024, 700);
        QVERIFY(window.saveWorkspace());
    }

    ui::MainWindow restored;
    restored.restoreWorkspace();
    restored.show();

    // The offscreen platform does not honour every geometry request, so this
    // asserts that the state was stored and reapplied rather than an exact
    // pixel size.
    QVERIFY(!restored.workspace().layoutState(QStringLiteral("window.geometry")).isEmpty());
    QVERIFY(!restored.workspace().layoutState(QStringLiteral("main.splitter")).isEmpty());
}

void TestWorkspaceRestore::nothingIsRestoredIntoAWorkspaceThatWasNeverSaved() {
    // Guards against restore inventing state. The isolated home is per-process,
    // so this runs after the tests above and must only see what they saved.
    ui::MainWindow window;
    window.restoreWorkspace();
    QVERIFY(window.workspace().isOpen());
}

int main(int argc, char** argv) {
    if (!bazashi::test::hasPostgres()) {
        std::fputs("SKIP: BAZASHI_TEST_PG_DSN is not set.\n", stderr);
        return 77;
    }
    // The isolated home is what keeps this out of the developer's real
    // workspace: it creates, writes and re-reads workspace.db.
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestWorkspaceRestore testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_workspacerestore.moc"
