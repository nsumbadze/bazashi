// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the application costs when it is just sitting there.
//
// The streaming budgets in tst_resultbudgets measure a 200 000-row result.
// This measures the other thing people notice: a client with one connection
// open and nothing running, which is the state it spends almost all of its
// time in. A database client that costs hundreds of megabytes to have open is
// one people close between uses, and a client people close is one they stop
// reaching for.
//
// Recorded on every run. The thresholds are deliberately generous -- they
// catch a regression that adds a hundred megabytes, not one that adds five.

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTest>
#include <QTreeView>

#include "../integration/PgTestFixture.h"
#include "app/Connection.h"
#include "support/TestSupport.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"

using namespace bazashi;

namespace {

qint64 fieldFromProcStatus(const char* prefix) {
    QFile status(QStringLiteral("/proc/self/status"));
    if (!status.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return -1;
    }
    // Not atEnd(): procfs reports a size of zero and QFile believes it, which
    // silently makes every measurement here return nothing and pass.
    while (true) {
        const QByteArray line = status.readLine();
        if (line.isEmpty()) {
            return -1;
        }
        if (line.startsWith(prefix)) {
            return QString::fromLatin1(line)
                .remove(QString::fromLatin1(prefix))
                .remove(QStringLiteral("kB"))
                .trimmed()
                .toLongLong();
        }
    }
}

qint64 currentRssMb() {
    return fieldFromProcStatus("VmRSS:") / 1024;
}

} // namespace

class TestIdleFootprint : public QObject {
    Q_OBJECT

private slots:
    void anOpenConnectionCostsLittleWhileIdle();
    void closingAConnectionGivesTheMemoryBack();
    void aWindowWithNothingOpenStartsQuickly();
};

void TestIdleFootprint::aWindowWithNothingOpenStartsQuickly() {
    const qint64 before = currentRssMb();
    QVERIFY2(before > 0, "could not read VmRSS; this would measure nothing");

    QElapsedTimer elapsed;
    elapsed.start();
    auto window = std::make_unique<ui::MainWindow>();
    window->restoreWorkspace();
    const qint64 constructionMs = elapsed.elapsed();

    const qint64 after = currentRssMb();
    qInfo("empty window: %lld MB resident (+%lld), built in %lld ms",
          static_cast<long long>(after),
          static_cast<long long>(after - before),
          static_cast<long long>(constructionMs));

    // Generous: this catches a regression that adds a hundred megabytes to an
    // empty window, not one that adds five.
    QVERIFY2(after - before < 150,
             qPrintable(QStringLiteral("an empty window added %1 MB").arg(after - before)));
    QVERIFY2(constructionMs < 3000,
             qPrintable(QStringLiteral("the window took %1 ms to build").arg(constructionMs)));
}

void TestIdleFootprint::anOpenConnectionCostsLittleWhileIdle() {
    auto window = std::make_unique<ui::MainWindow>();
    const qint64 before = currentRssMb();
    QVERIFY(before > 0);

    db::ConnectionConfig config = test::configFromDsn();
    config.name = QStringLiteral("idle");
    app::Connection* connection = window->addConnection(config, test::passwordFromDsn());
    QVERIFY(connection != nullptr);
    QSignalSpy opened(connection, &app::Connection::opened);
    QVERIFY(test::waitForCount(opened, 1, 15000));

    // Everything a connection sets up on its own: two sessions on I/O threads,
    // the schema tree's first load, and the completion catalog.
    QTest::qWait(1500);

    const qint64 after = currentRssMb();
    qInfo("one open connection, idle: %lld MB resident (+%lld over an empty window)",
          static_cast<long long>(after),
          static_cast<long long>(after - before));

    QVERIFY2(after - before < 120,
             qPrintable(QStringLiteral("one idle connection added %1 MB").arg(after - before)));
}

void TestIdleFootprint::closingAConnectionGivesTheMemoryBack() {
    auto window = std::make_unique<ui::MainWindow>();

    db::ConnectionConfig config = test::configFromDsn();
    config.name = QStringLiteral("churn");
    app::Connection* connection = window->addConnection(config, test::passwordFromDsn());
    QVERIFY(connection != nullptr);
    QSignalSpy opened(connection, &app::Connection::opened);
    QVERIFY(test::waitForCount(opened, 1, 15000));
    QTest::qWait(800);

    const qint64 settled = currentRssMb();

    // Open and close a console ten times. Each one builds an editor, a grid, a
    // model and a completer; leaking any of them is the sort of thing that
    // makes a long session heavier and heavier for no visible reason.
    for (int round = 0; round < 10; ++round) {
        ui::QueryTab* tab = window->addQueryTab(connection);
        QVERIFY(tab != nullptr);
        QVERIFY(window->commands().invoke(QStringLiteral("query.closeTab")));
        QApplication::processEvents();
    }
    QTest::qWait(500);
    QApplication::processEvents();

    const qint64 after = currentRssMb();
    qInfo("after ten console open/close rounds: %lld MB (was %lld)",
          static_cast<long long>(after),
          static_cast<long long>(settled));

    // Allocator behaviour makes an exact return impossible to assert, so this
    // is about the shape: ten tabs must not cost ten tabs' worth for ever.
    QVERIFY2(after - settled < 40,
             qPrintable(QStringLiteral("ten opened and closed consoles left %1 MB behind")
                            .arg(after - settled)));
}

int main(int argc, char** argv) {
    if (!bazashi::test::hasPostgres()) {
        return 77;
    }
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestIdleFootprint testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_idlefootprint.moc"
