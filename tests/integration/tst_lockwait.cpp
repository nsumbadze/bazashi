// SPDX-License-Identifier: GPL-3.0-or-later
//
// "Waiting on": a statement stuck behind another session's lock, and the
// probe that names that session from a third.

#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <memory>

#include "PgSessionHarness.h"
#include "PgTestFixture.h"
#include "app/BlockerProbe.h"
#include "app/Connection.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

constexpr auto kTable = "app.lock_wait_test";

} // namespace

class TestLockWait : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aLockWaitNamesTheSessionHoldingTheLock();
    void aStatementNobodyBlocksHasNothingToName();

private:
    test::SessionHarness* m_setup = nullptr;
};

void TestLockWait::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    m_setup = new test::SessionHarness();
    QVERIFY(m_setup->open());
    m_setup->run(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QLatin1String(kTable)));
    const auto created =
        m_setup->run(QStringLiteral("CREATE TABLE %1 (id int)").arg(QLatin1String(kTable)));
    QVERIFY2(!created.summary.error.isError(), qPrintable(created.summary.error.message()));
}

void TestLockWait::cleanup() {
    if (m_setup != nullptr) {
        m_setup->run(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QLatin1String(kTable)));
        delete m_setup;
        m_setup = nullptr;
    }
}

void TestLockWait::aLockWaitNamesTheSessionHoldingTheLock() {
    test::SessionHarness holder;
    QVERIFY(holder.open());
    test::SessionHarness waiter;
    QVERIFY(waiter.open());

    const QString holderPid = holder.run(QStringLiteral("SELECT pg_backend_pid()")).cell(0, 0);
    const QString waiterPid = waiter.run(QStringLiteral("SELECT pg_backend_pid()")).cell(0, 0);
    QVERIFY(!holderPid.isEmpty());
    QVERIFY(!waiterPid.isEmpty());

    QVERIFY(!holder.run(QStringLiteral("BEGIN")).summary.error.isError());
    QVERIFY(!holder
                 .run(QStringLiteral("LOCK TABLE %1 IN ACCESS EXCLUSIVE MODE")
                          .arg(QLatin1String(kTable)))
                 .summary.error.isError());
    const quint64 stuck =
        waiter.start(QStringLiteral("SELECT count(*) FROM %1").arg(QLatin1String(kTable)));

    app::Connection connection(test::configFromDsn());
    QSignalSpy opened(&connection, &app::Connection::opened);
    connection.open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    app::BlockerProbe probe(&connection);
    QSignalSpy found(&probe, &app::BlockerProbe::blockersFound);
    // The waiter needs a moment to reach the lock queue; ask until it has.
    QList<core::LockBlocker> blockers;
    for (int attempt = 0; attempt < 50 && blockers.isEmpty(); ++attempt) {
        found.clear();
        QVERIFY(probe.probe(waiterPid.toInt()));
        QVERIFY(test::waitForCount(found, 1, 10000));
        QCOMPARE(found.at(0).at(0).toInt(), waiterPid.toInt());
        blockers = found.at(0).at(1).value<QList<core::LockBlocker>>();
        if (blockers.isEmpty()) {
            QTest::qWait(100);
        }
    }

    // Let go before asserting, so a failure does not leave the waiter stuck.
    QVERIFY(!holder.run(QStringLiteral("ROLLBACK")).summary.error.isError());
    const test::ExecutionOutcome released = waiter.await(stuck);
    QVERIFY(released.finished);

    QCOMPARE(blockers.size(), 1);
    QCOMPARE(blockers.front().pid, holderPid.toLongLong());
    QCOMPARE(blockers.front().state, QStringLiteral("idle in transaction"));
    QVERIFY(blockers.front().stateSeconds >= 0);
    QVERIFY2(core::describeBlockers(blockers).startsWith(
                 QStringLiteral("Waiting on pid %1").arg(holderPid)),
             qPrintable(core::describeBlockers(blockers)));
}

void TestLockWait::aStatementNobodyBlocksHasNothingToName() {
    test::SessionHarness idle;
    QVERIFY(idle.open());
    const QString pid = idle.run(QStringLiteral("SELECT pg_backend_pid()")).cell(0, 0);

    app::Connection connection(test::configFromDsn());
    QSignalSpy opened(&connection, &app::Connection::opened);
    connection.open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    app::BlockerProbe probe(&connection);
    QSignalSpy found(&probe, &app::BlockerProbe::blockersFound);
    QVERIFY(probe.probe(pid.toInt()));
    QVERIFY(test::waitForCount(found, 1, 10000));
    QVERIFY(found.at(0).at(1).value<QList<core::LockBlocker>>().isEmpty());
    // One question at a time, and a closed answer frees the probe.
    QVERIFY(!probe.isProbing());
}

BAZASHI_INTEGRATION_MAIN(TestLockWait)
#include "tst_lockwait.moc"
