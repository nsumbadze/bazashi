// SPDX-License-Identifier: GPL-3.0-or-later
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include "PgTestFixture.h"
#include "db/pg/PgSession.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {
struct Outcome {
    bool finished = false;
    QList<db::ResultChunkPtr> chunks;
    db::CommandSummary summary;
};

Outcome run(db::pg::PgSession& session,
            const QString& sql,
            db::ResultLimits limits = {},
            bool retain = true) {
    static quint64 nextId = 1;
    db::ExecuteRequest request;
    request.executionId = nextId++;
    request.sql = sql.toUtf8();
    request.resultLimits = limits;
    request.chunkRows = 16;
    Outcome outcome;
    QSignalSpy finished(&session, &db::pg::PgSession::resultFinished);
    const auto rows = QObject::connect(&session,
                                       &db::pg::PgSession::rowsChunk,
                                       &session,
                                       [&](quint64 id, const db::ResultChunkPtr& chunk) {
                                           if (id == request.executionId && retain) {
                                               outcome.chunks.append(chunk);
                                           }
                                       });
    session.execute(request);
    const int index = test::waitForResult(finished, request.executionId, 15000);
    QObject::disconnect(rows);
    if (index >= 0) {
        outcome.finished = true;
        outcome.summary = qvariant_cast<db::CommandSummary>(finished.at(index).at(1));
    }
    return outcome;
}

bool open(db::pg::PgSession& session, bool readOnly = false) {
    auto config = test::configFromDsn();
    config.readOnly = readOnly;
    QSignalSpy opened(&session, &db::pg::PgSession::opened);
    session.open(config, test::passwordFromDsn());
    return test::waitForCount(opened, 1, 10000);
}
} // namespace

class TestResultLimits : public QObject {
    Q_OBJECT
private slots:
    void init() { QTest::failOnWarning(QRegularExpression(QStringLiteral(".*"))); }
    void rowLimitPreservesPartialRowsAndDrains();
    void anExactLimitStillProducesACompleteResult();
    void wideRowsAreRefusedBeforeCopying();
    void byteLimitCountsCellStorageAsWellAsPayload();
    void sessionsShareMemoryUntilConsumersReleaseResults();
    void streamingReleasesChunksAndCanExceedTheLiveBudgetInTotal();
    void limitsKeepTheServerTransactionState();
    void concurrentCancelsStayWithTheirSessions();
};

void TestResultLimits::rowLimitPreservesPartialRowsAndDrains() {
    db::pg::PgSession session;
    QVERIFY(open(session));
    const auto outcome = run(session,
                             QStringLiteral("SELECT generate_series(1,100000)"),
                             {.maxBytes = 0, .maxRows = 37});
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.rowsDelivered, quint64{37});
    QCOMPARE(outcome.summary.state, db::ResultState::Partial);
    QCOMPARE(outcome.summary.error.kind(), core::ErrorKind::ResourceLimit);
    QVERIFY(outcome.summary.error.sqlState().isEmpty());
    QVERIFY(!outcome.summary.error.nextAction().isEmpty());
    QCOMPARE(session.state(), db::pg::PgSession::State::Idle);
    const auto next = run(session, QStringLiteral("SELECT 42"));
    QVERIFY(next.finished);
    QCOMPARE(next.summary.state, db::ResultState::Complete);
    QCOMPARE(next.chunks.front()->value(0, 0).text, QStringLiteral("42"));
}

void TestResultLimits::anExactLimitStillProducesACompleteResult() {
    db::pg::PgSession session;
    QVERIFY(open(session));
    const auto outcome = run(
        session, QStringLiteral("SELECT generate_series(1,37)"), {.maxBytes = 0, .maxRows = 37});
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.rowsDelivered, quint64{37});
    QCOMPARE(outcome.summary.state, db::ResultState::Complete);
}

void TestResultLimits::wideRowsAreRefusedBeforeCopying() {
    auto budget = std::make_shared<db::ResultMemoryBudget>(1024);
    db::pg::PgSession session(nullptr, budget);
    QVERIFY(open(session));
    const auto outcome =
        run(session, QStringLiteral("SELECT repeat('x',4096)"), db::ResultLimits::streaming());
    QVERIFY(outcome.finished);
    QVERIFY(outcome.chunks.isEmpty());
    QCOMPARE(outcome.summary.state, db::ResultState::Failed);
    QCOMPARE(outcome.summary.error.kind(), core::ErrorKind::ResourceLimit);
    QCOMPARE(budget->usedBytes(), std::size_t{0});
    QCOMPARE(run(session, QStringLiteral("SELECT 1")).summary.state, db::ResultState::Complete);
}

void TestResultLimits::byteLimitCountsCellStorageAsWellAsPayload() {
    auto budget = std::make_shared<db::ResultMemoryBudget>(4096);
    db::pg::PgSession session(nullptr, budget);
    QVERIFY(open(session));
    const auto outcome = run(session,
                             QStringLiteral("SELECT NULL FROM generate_series(1,1000)"),
                             {.maxBytes = 512, .maxRows = 0});
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, db::ResultState::Partial);
    QVERIFY(outcome.summary.rowsDelivered > 0);
    QVERIFY(outcome.summary.rowsDelivered < 1000);
    QVERIFY(budget->usedBytes() <= 512);
    std::size_t actual = 0;
    for (const auto& chunk : outcome.chunks) {
        actual += sizeof(db::ResultChunk) + chunk->payloadSize() +
                  static_cast<std::size_t>(chunk->rowCount()) * sizeof(db::Cell);
    }
    QCOMPARE(budget->usedBytes(), actual);
}

void TestResultLimits::sessionsShareMemoryUntilConsumersReleaseResults() {
    auto budget = std::make_shared<db::ResultMemoryBudget>(1024);
    db::pg::PgSession first(nullptr, budget);
    db::pg::PgSession second(nullptr, budget);
    QVERIFY(open(first));
    QVERIFY(open(second));
    auto kept = run(first, QStringLiteral("SELECT repeat('a',600)"));
    QCOMPARE(kept.summary.state, db::ResultState::Complete);
    QVERIFY(budget->usedBytes() > 600);
    const auto refused = run(second, QStringLiteral("SELECT repeat('b',600)"));
    QVERIFY(refused.finished);
    QCOMPARE(refused.summary.error.kind(), core::ErrorKind::ResourceLimit);
    QVERIFY(refused.chunks.isEmpty());
    kept.chunks.clear();
    QCOMPARE(budget->usedBytes(), std::size_t{0});
    QCOMPARE(run(second, QStringLiteral("SELECT repeat('b',600)")).summary.state,
             db::ResultState::Complete);
}

void TestResultLimits::streamingReleasesChunksAndCanExceedTheLiveBudgetInTotal() {
    auto budget = std::make_shared<db::ResultMemoryBudget>(4096);
    db::pg::PgSession session(nullptr, budget);
    QVERIFY(open(session));
    const auto outcome = run(session,
                             QStringLiteral("SELECT repeat('x',80) "
                                            "FROM generate_series(1,1000)"),
                             db::ResultLimits::streaming(),
                             false);
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, db::ResultState::Complete);
    QCOMPARE(outcome.summary.rowsDelivered, quint64{1000});
    QCOMPARE(budget->usedBytes(), std::size_t{0});
}

void TestResultLimits::limitsKeepTheServerTransactionState() {
    db::pg::PgSession session;
    QVERIFY(open(session, true));
    QCOMPARE(run(session, QStringLiteral("BEGIN")).summary.state, db::ResultState::Complete);
    const auto outcome = run(
        session, QStringLiteral("SELECT generate_series(1,100)"), {.maxBytes = 0, .maxRows = 7});
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.error.kind(), core::ErrorKind::ResourceLimit);
    QVERIFY(db::isInTransaction(outcome.summary.transactionState));
    const auto rollback = run(session, QStringLiteral("ROLLBACK"));
    QVERIFY(rollback.finished);
    QCOMPARE(rollback.summary.state, db::ResultState::Complete);
    QCOMPARE(rollback.summary.transactionState, db::TransactionState::Idle);
}

void TestResultLimits::concurrentCancelsStayWithTheirSessions() {
    db::pg::PgSession first;
    db::pg::PgSession second;
    db::pg::PgSession third;
    QVERIFY(open(first));
    QVERIFY(open(second));
    QVERIFY(open(third));
    QSignalSpy firstFinished(&first, &db::pg::PgSession::resultFinished);
    QSignalSpy secondFinished(&second, &db::pg::PgSession::resultFinished);
    QSignalSpy thirdFinished(&third, &db::pg::PgSession::resultFinished);
    db::ExecuteRequest request;
    request.executionId = 500;
    request.sql = "SELECT pg_sleep(30)";
    first.execute(request);
    second.execute(request);
    request.executionId = 501;
    third.execute(request);
    QTest::qWait(200);
    first.cancel(500);
    second.cancel(500);
    third.cancel(501);
    const int firstIndex = test::waitForResult(firstFinished, 500);
    const int secondIndex = test::waitForResult(secondFinished, 500);
    const int thirdIndex = test::waitForResult(thirdFinished, 501);
    QVERIFY(firstIndex >= 0 && secondIndex >= 0 && thirdIndex >= 0);
    for (const auto& record : {firstFinished.at(firstIndex),
                               secondFinished.at(secondIndex),
                               thirdFinished.at(thirdIndex)}) {
        const auto summary = qvariant_cast<db::CommandSummary>(record.at(1));
        QVERIFY2(summary.state == db::ResultState::Cancelled, qPrintable(summary.error.message()));
        QCOMPARE(summary.error.sqlState(), QStringLiteral("57014"));
    }
    for (auto* session : {&first, &second, &third}) {
        const auto next = run(*session, QStringLiteral("SELECT 42"));
        QVERIFY(next.finished);
        QVERIFY2(next.summary.state == db::ResultState::Complete,
                 qPrintable(next.summary.error.message()));
    }
}

int main(int argc, char** argv) {
    if (!test::hasPostgres()) {
        return 77;
    }
    test::IsolatedHome home;
    QCoreApplication app(argc, argv);
    TestResultLimits tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_resultlimits.moc"
