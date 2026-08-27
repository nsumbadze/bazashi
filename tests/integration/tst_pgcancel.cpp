// SPDX-License-Identifier: GPL-3.0-or-later
//
// Cancellation is the feature that separates a database client from a query
// runner, and the one that is easiest to fake. Every test here insists on
// evidence from the *server* -- SQLSTATE 57014, or the backend disappearing --
// rather than on the client having stopped showing a result.

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

#include "PgSessionHarness.h"
#include "PgTestFixture.h"
#include "db/pg/PgError.h"
#include "support/TestSupport.h"

using namespace bazashi;
using bazashi::db::ResultState;

class TestPgCancel : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void cancelKillsTheQueryOnTheServer();
    void cancelledQueryReleasesTheBackend();
    void rowsAlreadyDeliveredSurviveCancellation();
    void repeatedCancelIsHarmless();
    void cancelAfterCompletionIsIgnored();
    void cancelWithAStaleExecutionIdIsIgnored();
    void cancelOnAnIdleSessionIsIgnored();
    void sessionIsFullyUsableAfterACancel();
    void closingDuringAQueryReportsTheExecution();

private:
    std::unique_ptr<test::SessionHarness> m_harness;
};

void TestPgCancel::init() {
    m_harness = std::make_unique<test::SessionHarness>();
    QVERIFY2(m_harness->open(), qPrintable(m_harness->openError().message()));
}

void TestPgCancel::cleanup() {
    m_harness.reset();
}

void TestPgCancel::cancelKillsTheQueryOnTheServer() {
    const quint64 id = m_harness->start(QStringLiteral("SELECT pg_sleep(30)"));

    // Let the statement reach the server before asking for it back.
    QTest::qWait(200);

    QElapsedTimer latency;
    latency.start();
    m_harness->session().cancel(id);

    const auto outcome = m_harness->await(id, 20000);
    const qint64 elapsedMs = latency.elapsed();

    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Cancelled);
    // The only proof that matters. Anything else would mean we merely stopped
    // listening while the server carried on for another 30 seconds.
    QCOMPARE(outcome.summary.error.sqlState(), QString::fromUtf8(db::pg::sqlstate::kQueryCanceled));
    QCOMPARE(outcome.summary.error.kind(), core::ErrorKind::Cancelled);

    // A tolerant assertion with the real number recorded. A one-second deadline
    // reads as rigorous and is simply flaky on a loaded runner; recording the
    // latency still makes a regression from 40 ms to 4 s visible in the trend.
    qInfo("cancel latency: %lld ms", static_cast<long long>(elapsedMs));
    QVERIFY2(elapsedMs < 10000, qPrintable(QStringLiteral("cancel took %1 ms").arg(elapsedMs)));
}

void TestPgCancel::cancelledQueryReleasesTheBackend() {
    // Independent confirmation, asked of the server from a second connection.
    //
    // Scoped to *this* session's backend pid rather than to "any backend
    // running pg_sleep": the container is shared between test binaries, and a
    // global assertion would fail because of somebody else's connection rather
    // than because of anything this test did.
    const auto pidResult = m_harness->run(QStringLiteral("SELECT pg_backend_pid()"));
    QCOMPARE(pidResult.summary.state, ResultState::Complete);
    const QString backendPid = pidResult.cell(0, 0);
    QVERIFY(!backendPid.isEmpty());

    const quint64 id = m_harness->start(QStringLiteral("SELECT pg_sleep(30)"));
    QTest::qWait(200);
    m_harness->session().cancel(id);
    QVERIFY(m_harness->await(id, 20000).finished);

    test::SessionHarness observer;
    QVERIFY(observer.open());

    // Give the backend a moment to settle after reporting 57014.
    QTest::qWait(300);
    const auto outcome = observer.run(
        QStringLiteral("SELECT state FROM pg_stat_activity WHERE pid = %1").arg(backendPid));

    QCOMPARE(outcome.summary.state, ResultState::Complete);
    QCOMPARE(outcome.totalRows(), 1);
    QVERIFY2(
        outcome.cell(0, 0) != QStringLiteral("active"),
        qPrintable(QStringLiteral("backend %1 is still active after a cancel").arg(backendPid)));
}

void TestPgCancel::rowsAlreadyDeliveredSurviveCancellation() {
    // PostgreSQL can deliver rows and then a cancellation. Throwing them away
    // would discard work the user already waited for; the result is reported as
    // cancelled *with* its partial rows. See docs/adr/0006.
    quint64 id = 0;
    bool cancelledOnFirstChunk = false;

    QObject::connect(&m_harness->session(),
                     &db::pg::PgSession::rowsChunk,
                     m_harness.get(),
                     [&](quint64 chunkId, const db::ResultChunkPtr&) {
                         if (!cancelledOnFirstChunk && chunkId == id) {
                             cancelledOnFirstChunk = true;
                             m_harness->session().cancel(id);
                         }
                     });

    id = m_harness->start(QStringLiteral("SELECT * FROM app.wide_rows(400000) ORDER BY id"));
    const auto outcome = m_harness->await(id, 120000);

    QVERIFY(outcome.finished);
    if (outcome.summary.state == ResultState::Complete) {
        QSKIP("the query finished before the first chunk could be cancelled");
    }

    QCOMPARE(outcome.summary.state, ResultState::Cancelled);
    QVERIFY2(outcome.totalRows() > 0, "rows delivered before the cancel must be kept");
    QCOMPARE(outcome.summary.rowsDelivered, static_cast<quint64>(outcome.totalRows()));
    QCOMPARE(outcome.columns.size(), 10);
}

void TestPgCancel::repeatedCancelIsHarmless() {
    // Users press Escape more than once. That must not corrupt the protocol
    // stream or produce a second resultFinished.
    const quint64 id = m_harness->start(QStringLiteral("SELECT pg_sleep(30)"));
    QTest::qWait(200);

    QSignalSpy finished(&m_harness->session(), &db::pg::PgSession::resultFinished);

    m_harness->session().cancel(id);
    m_harness->session().cancel(id);
    m_harness->session().cancel(id);

    const auto outcome = m_harness->await(id, 20000);
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Cancelled);
    QCOMPARE(finished.count(), 1);
}

void TestPgCancel::cancelAfterCompletionIsIgnored() {
    const quint64 id = m_harness->start(QStringLiteral("SELECT 1"));
    const auto outcome = m_harness->await(id);
    QCOMPARE(outcome.summary.state, ResultState::Complete);

    QSignalSpy finished(&m_harness->session(), &db::pg::PgSession::resultFinished);
    m_harness->session().cancel(id);
    QTest::qWait(200);

    QCOMPARE(finished.count(), 0);
    QCOMPARE(m_harness->session().state(), db::pg::PgSession::State::Idle);
}

void TestPgCancel::cancelWithAStaleExecutionIdIsIgnored() {
    // The race this guards: a cancel aimed at statement N arrives just after N
    // finished and N+1 started. Matching on the id rather than on "whatever is
    // running" is what stops it killing the wrong query.
    const quint64 first = m_harness->start(QStringLiteral("SELECT 1"));
    QVERIFY(m_harness->await(first).finished);

    const quint64 second = m_harness->start(QStringLiteral("SELECT pg_sleep(1)"));
    m_harness->session().cancel(first); // stale

    const auto outcome = m_harness->await(second, 20000);
    QVERIFY(outcome.finished);
    QVERIFY2(outcome.summary.state == ResultState::Complete,
             "a stale cancel must not affect the statement that is actually running");
}

void TestPgCancel::cancelOnAnIdleSessionIsIgnored() {
    QSignalSpy finished(&m_harness->session(), &db::pg::PgSession::resultFinished);
    m_harness->session().cancel(12345);
    QTest::qWait(100);
    QCOMPARE(finished.count(), 0);
    QCOMPARE(m_harness->session().state(), db::pg::PgSession::State::Idle);
}

void TestPgCancel::sessionIsFullyUsableAfterACancel() {
    // The connection has to be drained to null before it can be reused. If the
    // drain were skipped this is where it would show.
    const quint64 id = m_harness->start(QStringLiteral("SELECT pg_sleep(30)"));
    QTest::qWait(200);
    m_harness->session().cancel(id);
    QVERIFY(m_harness->await(id, 20000).finished);

    QCOMPARE(m_harness->session().state(), db::pg::PgSession::State::Idle);

    const auto after = m_harness->run(QStringLiteral("SELECT 42 AS answer"));
    QCOMPARE(after.summary.state, ResultState::Complete);
    QCOMPARE(after.cell(0, 0), QStringLiteral("42"));
}

void TestPgCancel::closingDuringAQueryReportsTheExecution() {
    // Quitting while a query runs must not leave a caller waiting forever for a
    // resultFinished that will never come.
    const quint64 id = m_harness->start(QStringLiteral("SELECT pg_sleep(30)"));
    QTest::qWait(200);

    m_harness->session().close();

    const auto outcome = m_harness->await(id, 5000);
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Failed);
    QCOMPARE(outcome.summary.error.kind(), core::ErrorKind::Connection);
    QVERIFY(!outcome.summary.error.nextAction().isEmpty());
}

BAZASHI_INTEGRATION_MAIN(TestPgCancel)
#include "tst_pgcancel.moc"
