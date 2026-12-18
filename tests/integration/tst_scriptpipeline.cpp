// SPDX-License-Identifier: GPL-3.0-or-later
//
// PgSession's script pipeline against a real server. The file-reading side is
// not involved: statements are split here and fed on demand, the way the
// reader thread answers scriptWantsInput.

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <functional>
#include <optional>

#include "PgSessionHarness.h"
#include "PgTestFixture.h"
#include "core/sql/ScriptSplitter.h"
#include "db/api/ScriptRun.h"
#include "support/TestSupport.h"

using namespace bazashi;
using db::ScriptOutcome;

namespace {

constexpr auto kTable = "app.script_pipeline_test";

struct RunResult {
    bool finished = false;
    db::ScriptSummary summary;
    core::ScriptLog log;
    core::ScriptNotices notices;
    std::vector<db::ScriptResult> results;
    qint64 resultsNotKept = 0;
    qint64 lastSent = 0;
    qint64 lastDone = 0;
    int backendPid = 0;
    int progressReports = 0;
    std::size_t mostResultsInOneReport = 0;
};

db::ScriptStatements splitAll(const QByteArray& sql) {
    core::sql::ScriptSplitter splitter;
    splitter.feed(sql);
    splitter.finish();
    db::ScriptStatements statements;
    while (std::optional<core::sql::ScriptStatement> statement = splitter.next()) {
        statements.push_back(*std::move(statement));
    }
    Q_ASSERT(!splitter.refusal());
    return statements;
}

/// Runs a script and waits for scriptFinished. `onStarted` runs once the
/// first progress report arrives, for tests that act mid-run.
RunResult runScript(db::pg::PgSession& session,
                    const QByteArray& sql,
                    db::ScriptRunRequest request,
                    std::size_t batchSize = 50,
                    const std::function<void(quint64 runId)>& onStarted = {},
                    int timeoutMs = 60000) {
    static quint64 nextRunId = 1;
    request.runId = nextRunId++;
    const quint64 runId = request.runId;

    db::ScriptStatements statements = splitAll(sql);
    std::size_t next = 0;
    RunResult result;
    bool started = false;

    QList<QMetaObject::Connection> connections;
    connections << QObject::connect(
        &session, &db::pg::PgSession::scriptWantsInput, &session, [&](quint64 id) {
            if (id != runId) {
                return;
            }
            if (next >= statements.size()) {
                session.endScriptInput(runId);
                return;
            }
            db::ScriptStatements batch;
            for (; next < statements.size() && batch.size() < batchSize; ++next) {
                batch.push_back(statements.at(next));
            }
            // Queued, as from the reader thread: never re-entered from the
            // signal that asked for it.
            QMetaObject::invokeMethod(
                &session,
                [&session, runId, batch = std::move(batch)]() mutable {
                    session.appendScriptStatements(runId, std::move(batch));
                },
                Qt::QueuedConnection);
        });
    connections << QObject::connect(&session,
                                    &db::pg::PgSession::scriptProgress,
                                    &session,
                                    [&](quint64 id, const db::ScriptProgress& progress) {
                                        if (id != runId) {
                                            return;
                                        }
                                        ++result.progressReports;
                                        result.lastSent = progress.sent;
                                        result.lastDone = progress.done;
                                        result.backendPid = progress.backendPid;
                                        result.log.merge(progress.log);
                                        result.notices.merge(progress.notices);
                                        result.mostResultsInOneReport = std::max(
                                            result.mostResultsInOneReport, progress.results.size());
                                        for (const db::ScriptResult& kept : progress.results) {
                                            result.results.push_back(kept);
                                        }
                                        result.resultsNotKept += progress.resultsNotKept;
                                        if (!started && onStarted) {
                                            started = true;
                                            onStarted(runId);
                                        }
                                    });
    QSignalSpy finished(&session, &db::pg::PgSession::scriptFinished);

    session.runScript(request);
    QElapsedTimer timer;
    timer.start();
    while (finished.isEmpty() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    for (const auto& connection : connections) {
        QObject::disconnect(connection);
    }
    if (!finished.isEmpty()) {
        result.finished = true;
        result.summary = qvariant_cast<db::ScriptSummary>(finished.at(0).at(1));
    }
    return result;
}

db::ScriptRunRequest smallWindows(db::ScriptMode mode) {
    db::ScriptRunRequest request;
    request.mode = mode;
    // Small windows put errors and cancels in the middle of a pipeline rather
    // than conveniently at its start.
    request.windowStatements = 4;
    return request;
}

QByteArray inserts(int from, int to) {
    QByteArray sql;
    for (int i = from; i <= to; ++i) {
        sql += "INSERT INTO " + QByteArray(kTable) + " VALUES (" + QByteArray::number(i) + ");\n";
    }
    return sql;
}

} // namespace

class TestScriptPipeline : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aDryRunRunsEverythingAndSavesNothing();
    void commitSavesEverything();
    void manyWindowsCollapseIntoOneLogEntry();
    void anErrorMidWindowRollsBackAndNamesTheFileLine();
    void theSessionIsReusableAfterAFailedRun();
    void aDeferredConstraintFailsAtCommitAndSavesNothing();
    void cancelRollsBackPromptly();
    void aReadOnlyConnectionRefusesWrites();
    void aReadOnlyRunCannotUpgradeItsTransaction();
    void aLargeSelectIsCappedAndTheRestDiscarded();
    void onlyTheNewestResultsAreKept();
    void resultsNotKeptAreCounted();
    void copyFromStdinFailsAndSavesNothing();
    void aSecondRunWhileBusyIsRefused();
    void noticesArriveWithTheLinesThatRaisedThem();

private:
    qint64 rowCount();
    test::SessionHarness* m_setup = nullptr;
};

void TestScriptPipeline::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    m_setup = new test::SessionHarness();
    QVERIFY(m_setup->open());
    m_setup->run(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QLatin1String(kTable)));
    const auto created = m_setup->run(
        QStringLiteral("CREATE TABLE %1 (id int PRIMARY KEY)").arg(QLatin1String(kTable)));
    QVERIFY2(!created.summary.error.isError(), qPrintable(created.summary.error.message()));
}

void TestScriptPipeline::cleanup() {
    if (m_setup != nullptr) {
        m_setup->run(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QLatin1String(kTable)));
        delete m_setup;
        m_setup = nullptr;
    }
}

qint64 TestScriptPipeline::rowCount() {
    const auto outcome =
        m_setup->run(QStringLiteral("SELECT count(*) FROM %1").arg(QLatin1String(kTable)));
    return outcome.cell(0, 0).toLongLong();
}

void TestScriptPipeline::aDryRunRunsEverythingAndSavesNothing() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    const RunResult run =
        runScript(harness.session(), inserts(1, 30), smallWindows(db::ScriptMode::DryRun));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Checked);
    QVERIFY(!run.summary.error.isError());
    QCOMPARE(run.summary.done, 30);
    QCOMPARE(rowCount(), 0);
    QCOMPARE(harness.session().state(), db::pg::PgSession::State::Idle);
    // What "Waiting on" asks the server about.
    QVERIFY(run.backendPid > 0);
}

void TestScriptPipeline::commitSavesEverything() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    const RunResult run =
        runScript(harness.session(), inserts(1, 30), smallWindows(db::ScriptMode::Commit));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Committed);
    QCOMPARE(rowCount(), 30);
}

void TestScriptPipeline::manyWindowsCollapseIntoOneLogEntry() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    db::ScriptRunRequest request = smallWindows(db::ScriptMode::Commit);
    request.windowStatements = 64;
    const RunResult run = runScript(harness.session(), inserts(1, 2000), request, 300);
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Committed);
    QCOMPARE(run.summary.sent, 2000);
    QCOMPARE(run.lastDone, 2000);
    QCOMPARE(run.log.entries().size(), 1U);
    QCOMPARE(run.log.entries().front().verb, QStringLiteral("INSERT"));
    QCOMPARE(run.log.entries().front().statements, 2000);
    QCOMPARE(run.log.entries().front().rows, 2000);
    QCOMPARE(rowCount(), 2000);
}

void TestScriptPipeline::anErrorMidWindowRollsBackAndNamesTheFileLine() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    // Statement 7 starts on line 7 and its error is on line 9.
    const QByteArray sql = inserts(1, 6) + "INSERT INTO " + QByteArray(kTable) +
                           "\nVALUES\n(no_such_column);\n" + inserts(7, 20);
    const RunResult run = runScript(harness.session(), sql, smallWindows(db::ScriptMode::Commit));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Failed);
    QVERIFY(run.summary.failure.has_value());
    QCOMPARE(run.summary.failure->ordinal, 7);
    QCOMPARE(run.summary.failure->line, 9);
    QVERIFY(run.summary.failure->statement.contains("no_such_column"));
    QCOMPARE(run.summary.error.sqlState(), QStringLiteral("42703"));
    QCOMPARE(run.summary.done, 6);
    QCOMPARE(rowCount(), 0);
}

void TestScriptPipeline::theSessionIsReusableAfterAFailedRun() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    const RunResult failed = runScript(
        harness.session(), "SELECT 1/0;\n" + inserts(1, 3), smallWindows(db::ScriptMode::Commit));
    QCOMPARE(failed.summary.outcome, ScriptOutcome::Failed);
    QCOMPARE(harness.session().state(), db::pg::PgSession::State::Idle);

    // Out of pipeline mode, and out of the transaction.
    const auto after = harness.run(QStringLiteral("SELECT 42"));
    QVERIFY(!after.summary.error.isError());
    QCOMPARE(after.cell(0, 0), QStringLiteral("42"));
    QCOMPARE(after.summary.transactionState, db::TransactionState::Idle);
}

void TestScriptPipeline::aDeferredConstraintFailsAtCommitAndSavesNothing() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    const QByteArray sql = "ALTER TABLE " + QByteArray(kTable) +
                           " ADD COLUMN parent int REFERENCES " + QByteArray(kTable) +
                           " DEFERRABLE INITIALLY DEFERRED;\n"
                           "INSERT INTO " +
                           QByteArray(kTable) + " VALUES (1, 999);\n";
    const RunResult run = runScript(harness.session(), sql, smallWindows(db::ScriptMode::Commit));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Failed);
    QCOMPARE(run.summary.error.sqlState(), QStringLiteral("23503"));
    // No statement in the file is to blame; COMMIT is.
    QVERIFY(!run.summary.failure.has_value());
    QCOMPARE(run.summary.done, 2);
    QCOMPARE(rowCount(), 0);
}

void TestScriptPipeline::cancelRollsBackPromptly() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    db::pg::PgSession& session = harness.session();
    QElapsedTimer sinceCancel;
    const RunResult run = runScript(
        session,
        inserts(1, 5) + "SELECT pg_sleep(30);\n" + inserts(6, 10),
        smallWindows(db::ScriptMode::Commit),
        50,
        [&session, &sinceCancel](quint64 runId) {
            sinceCancel.start();
            QMetaObject::invokeMethod(
                &session, [&session, runId] { session.cancelScript(runId); }, Qt::QueuedConnection);
        });
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Cancelled);
    QVERIFY(sinceCancel.isValid());
    const qint64 ms = sinceCancel.elapsed();
    qInfo("cancel to rolled back: %lld ms", ms);
    QVERIFY2(ms < 5000, qPrintable(QStringLiteral("took %1 ms").arg(ms)));
    QCOMPARE(rowCount(), 0);
    QCOMPARE(session.state(), db::pg::PgSession::State::Idle);
}

void TestScriptPipeline::aReadOnlyConnectionRefusesWrites() {
    test::SessionHarness harness(/*readOnly=*/true);
    QVERIFY(harness.open());
    const RunResult run =
        runScript(harness.session(), inserts(1, 3), smallWindows(db::ScriptMode::Commit));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Failed);
    QCOMPARE(run.summary.error.sqlState(), QStringLiteral("25006"));
    QCOMPARE(rowCount(), 0);
}

void TestScriptPipeline::aReadOnlyRunCannotUpgradeItsTransaction() {
    // The routes that defeat the session GUC alone. The first is refused by
    // the server because the runner has already taken a snapshot; the write
    // after it must then never happen.
    test::SessionHarness harness(/*readOnly=*/true);
    QVERIFY(harness.open());
    const RunResult run = runScript(harness.session(),
                                    "SET TRANSACTION READ WRITE;\n" + inserts(1, 1),
                                    smallWindows(db::ScriptMode::Commit));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Failed);
    QCOMPARE(run.summary.error.sqlState(), QStringLiteral("25001"));
    QCOMPARE(rowCount(), 0);

    const RunResult viaGuc = runScript(harness.session(),
                                       "SET default_transaction_read_only = off;\n" + inserts(1, 1),
                                       smallWindows(db::ScriptMode::Commit));
    QVERIFY(viaGuc.finished);
    QCOMPARE(viaGuc.summary.outcome, ScriptOutcome::Failed);
    QCOMPARE(viaGuc.summary.error.sqlState(), QStringLiteral("25006"));
    QCOMPARE(rowCount(), 0);
}

void TestScriptPipeline::aLargeSelectIsCappedAndTheRestDiscarded() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    const RunResult run = runScript(harness.session(),
                                    "SELECT generate_series(1, 50000);\n" + inserts(1, 2),
                                    smallWindows(db::ScriptMode::Commit));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Committed);
    QCOMPARE(run.results.size(), 1U);
    const db::ScriptResult& kept = run.results.front();
    QCOMPARE(kept.rowsKept, 1000U);
    QVERIFY(kept.truncated);
    QCOMPARE(kept.line, 1);
    QCOMPARE(kept.columns.size(), 1);
    // The statement it came from, for its tab's title: whole, because short.
    QCOMPARE(kept.statementHead, QByteArray("SELECT generate_series(1, 50000)"));
    QVERIFY(!kept.statementCut);
    // The log still reports what the server returned.
    QCOMPARE(run.log.entries().front().verb, QStringLiteral("SELECT"));
    QCOMPARE(run.log.entries().front().rows, 50000);
    QCOMPARE(rowCount(), 2);
}

void TestScriptPipeline::onlyTheNewestResultsAreKept() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    QByteArray sql;
    for (int i = 1; i <= 30; ++i) {
        sql += "SELECT " + QByteArray::number(i) + ";\n";
    }
    db::ScriptRunRequest request = smallWindows(db::ScriptMode::DryRun);
    request.keptResults = 20;
    const RunResult run = runScript(harness.session(), sql, request, 100);
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Checked);
    // Thirty finish within one or two reports; no report may carry more than
    // the cap, and the newest is never the one dropped.
    QVERIFY(run.mostResultsInOneReport <= 20U);
    QVERIFY(!run.results.empty());
    QCOMPARE(run.results.back().line, 30);
    // Each result carries its own statement, not the first or the last sent.
    QCOMPARE(run.results.back().statementHead, QByteArray("SELECT 30"));
    QCOMPARE(run.results.front().statementHead,
             "SELECT " + QByteArray::number(run.results.front().line));
    // Every one of the thirty is accounted for: reported, or counted as not
    // kept. A panel that says "N more were not kept" needs the second number.
    QCOMPARE(static_cast<qint64>(run.results.size()) + run.resultsNotKept, 30);
}

void TestScriptPipeline::resultsNotKeptAreCounted() {
    // Two kept of thirty: reports come at most ten times a second, so thirty
    // trivial SELECTs cannot all fit two to a report, and some must be dropped.
    test::SessionHarness harness;
    QVERIFY(harness.open());
    QByteArray sql;
    for (int i = 1; i <= 30; ++i) {
        sql += "SELECT " + QByteArray::number(i) + ";\n";
    }
    db::ScriptRunRequest request = smallWindows(db::ScriptMode::DryRun);
    request.keptResults = 2;
    const RunResult run = runScript(harness.session(), sql, request, 100);
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Checked);
    QVERIFY(run.mostResultsInOneReport <= 2U);
    QVERIFY(run.resultsNotKept > 0);
    QCOMPARE(static_cast<qint64>(run.results.size()) + run.resultsNotKept, 30);
}

void TestScriptPipeline::copyFromStdinFailsAndSavesNothing() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    const RunResult run = runScript(harness.session(),
                                    inserts(1, 2) + "COPY " + QByteArray(kTable) + " FROM STDIN;\n",
                                    smallWindows(db::ScriptMode::Commit));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Failed);
    QVERIFY(run.summary.failure.has_value());
    QCOMPARE(run.summary.failure->line, 3);
    QCOMPARE(rowCount(), 0);
}

void TestScriptPipeline::aSecondRunWhileBusyIsRefused() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    db::pg::PgSession& session = harness.session();
    QSignalSpy finished(&session, &db::pg::PgSession::scriptFinished);
    db::ScriptRunRequest first;
    first.runId = 9001;
    session.runScript(first);
    db::ScriptRunRequest second;
    second.runId = 9002;
    session.runScript(second);
    QVERIFY(test::waitForCount(finished, 1, 5000));
    QCOMPARE(finished.at(0).at(0).toULongLong(), 9002U);
    QCOMPARE(qvariant_cast<db::ScriptSummary>(finished.at(0).at(1)).outcome, ScriptOutcome::NotRun);
    session.endScriptInput(9001);
    QVERIFY(test::waitForCount(finished, 2, 10000));
    QCOMPARE(qvariant_cast<db::ScriptSummary>(finished.at(1).at(1)).outcome,
             ScriptOutcome::Checked);
}

void TestScriptPipeline::noticesArriveWithTheLinesThatRaisedThem() {
    test::SessionHarness harness;
    QVERIFY(harness.open());
    // Windows of four, so the notices fall in different windows and one of
    // them is raised by the first statement after a sync.
    const QByteArray sql =
        QByteArray("SELECT 1;\n"                                                   // 1
                   "DROP TABLE IF EXISTS app.script_notice_missing;\n"             // 2
                   "DO $$BEGIN RAISE WARNING 'careful here'; END$$;\n") +          // 3
        inserts(1, 5) +                                                            // 4-8
        QByteArray("DROP TABLE IF EXISTS app.script_notice_missing;\n"             // 9
                   "DO $$BEGIN RAISE NOTICE 'first line\nsecond line'; END$$;\n"); // 10-11
    const RunResult run = runScript(harness.session(), sql, smallWindows(db::ScriptMode::DryRun));
    QVERIFY(run.finished);
    QCOMPARE(run.summary.outcome, ScriptOutcome::Checked);

    QCOMPARE(run.notices.total(), 4);
    QCOMPARE(run.notices.warnings(), 1);
    QCOMPARE(run.notices.dropped(), 0);
    QCOMPARE(run.notices.entries().size(), 3U);

    // The same message twice is one entry spanning both lines. Matched on the
    // table name: the rest of the text depends on the server's language.
    const auto& entries = run.notices.entries();
    const auto missing = std::ranges::find_if(entries, [](const core::ScriptNotice& notice) {
        return notice.message.contains(QStringLiteral("script_notice_missing"));
    });
    QVERIFY(missing != entries.end());
    QCOMPARE(missing->severity, QStringLiteral("NOTICE"));
    QCOMPARE(missing->count, 2);
    QCOMPARE(missing->firstLine, 2);
    QCOMPARE(missing->lastLine, 9);

    const auto warning = std::ranges::find_if(entries, [](const core::ScriptNotice& notice) {
        return notice.severity == QStringLiteral("WARNING");
    });
    QVERIFY(warning != entries.end());
    QCOMPARE(warning->message, QStringLiteral("careful here"));
    QCOMPARE(warning->firstLine, 3);

    const auto multiline = std::ranges::find_if(entries, [](const core::ScriptNotice& notice) {
        return notice.message.startsWith(QStringLiteral("first line"));
    });
    QVERIFY(multiline != entries.end());
    QCOMPARE(multiline->message, QStringLiteral("first line second line"));
    QCOMPARE(multiline->firstLine, 10);

    QCOMPARE(harness.session().state(), db::pg::PgSession::State::Idle);
}

BAZASHI_INTEGRATION_MAIN(TestScriptPipeline)
#include "tst_scriptpipeline.moc"
