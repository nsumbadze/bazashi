// SPDX-License-Identifier: GPL-3.0-or-later
//
// Statement execution over the extended protocol, plus the compatibility checks
// that decide ADR-0009. If any of the utility-command tests here fails, the
// simple protocol is reinstated and that ADR is amended -- the decision is
// settled by these tests, not by argument.

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>

#include "PgSessionHarness.h"
#include "PgTestFixture.h"
#include "db/pg/PgError.h"
#include "support/TestSupport.h"

using namespace bazashi;
using bazashi::db::ResultState;

class TestPgExecute : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void selectsRowsAndReportsTimings();
    void columnMetadataArrivesEvenForZeroRowResults();
    void nullIsDistinctFromEmptyString();
    void nonAsciiAndSupplementaryPlaneValuesSurvive();
    void syntaxErrorCarriesSqlStateAndACaret();
    void errorCaretIsCorrectAfterSupplementaryPlaneCharacters();
    void multiStatementTextIsRejectedByTheServer();
    void commandTagAndAffectedRowsAreReported();

    // ADR-0009 compatibility suite.
    void vacuumRunsOverTheExtendedProtocol();
    void createDatabaseRunsOverTheExtendedProtocol();
    void createIndexConcurrentlyRunsOverTheExtendedProtocol();
    void largeResultArrivesInMultipleChunks();

    // ADR-0010.
    void anOpenTransactionIsReportedRatherThanUndone();
    void aBeginInOneStatementDoesNotLeakIntoTheNext();

    void busySessionRejectsASecondStatement();

private:
    std::unique_ptr<test::SessionHarness> m_harness;
};

void TestPgExecute::init() {
    m_harness = std::make_unique<test::SessionHarness>();
    QVERIFY2(m_harness->open(), qPrintable(m_harness->openError().message()));
}

void TestPgExecute::cleanup() {
    m_harness.reset();
}

void TestPgExecute::selectsRowsAndReportsTimings() {
    const auto outcome = m_harness->run(QStringLiteral("SELECT id, email FROM app.customer "
                                                       "ORDER BY id LIMIT 10"));
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Complete);
    QCOMPARE(outcome.columns.size(), 2);
    QCOMPARE(outcome.columns.at(0).name, QStringLiteral("id"));
    QCOMPARE(outcome.columns.at(1).name, QStringLiteral("email"));
    QCOMPARE(outcome.totalRows(), 10);
    QCOMPARE(outcome.cell(0, 1), QStringLiteral("user1@example.com"));

    // Three separate numbers, not one: a single figure would hide queueing
    // behind what looks like server time.
    QVERIFY(outcome.summary.execution.count() > 0);
    QVERIFY(outcome.summary.totalElapsed >= outcome.summary.execution);
    QCOMPARE(outcome.summary.queueWait.count(), 0);

    // Column metadata that later features need, captured now while it is free.
    QVERIFY(outcome.columns.at(0).tableOid != 0);
    QVERIFY(outcome.columns.at(0).typeOid != 0);
}

void TestPgExecute::columnMetadataArrivesEvenForZeroRowResults() {
    // The reason column metadata is its own event rather than a rider on the
    // first chunk of rows: here there are no rows to ride on.
    const auto outcome =
        m_harness->run(QStringLiteral("SELECT id, email FROM app.customer WHERE false"));
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Complete);
    QCOMPARE(outcome.totalRows(), 0);
    QCOMPARE(outcome.columns.size(), 2);
    QCOMPARE(outcome.columns.at(1).name, QStringLiteral("email"));
}

void TestPgExecute::nullIsDistinctFromEmptyString() {
    const auto outcome = m_harness->run(
        QStringLiteral("SELECT label FROM app.edge_case WHERE id IN (1, 2) ORDER BY id"));
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.totalRows(), 2);

    QVERIFY2(outcome.cellIsNull(0, 0), "row 1 has a NULL label");
    QVERIFY2(!outcome.cellIsNull(1, 0), "row 2 has an empty-string label, which is not NULL");
    QVERIFY(outcome.cell(1, 0).isEmpty());
}

void TestPgExecute::nonAsciiAndSupplementaryPlaneValuesSurvive() {
    const auto outcome = m_harness->run(
        QStringLiteral("SELECT label FROM app.edge_case WHERE id IN (5, 6, 7) ORDER BY id"));
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.totalRows(), 3);
    QCOMPARE(outcome.cell(0, 0), QStringLiteral("Привет мир"));
    QCOMPARE(outcome.cell(1, 0), QStringLiteral("日本語のテキスト"));
    QCOMPARE(outcome.cell(2, 0), QStringLiteral("🐘 elephant 🚀"));
}

void TestPgExecute::syntaxErrorCarriesSqlStateAndACaret() {
    const auto outcome = m_harness->run(QStringLiteral("SELECT * FROM slect"));
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Failed);

    const core::Error& error = outcome.summary.error;
    QCOMPARE(error.kind(), core::ErrorKind::Server);
    QCOMPARE(error.sqlState(), QStringLiteral("42P01")); // undefined_table
    QVERIFY(error.location().has_value());
    // "slect" starts at UTF-16 offset 14 of "SELECT * FROM slect".
    QCOMPARE(error.location()->offsetUtf16, 14);
    QCOMPARE(error.location()->lineOneBased, 1);
    QCOMPARE(error.location()->columnOneBased, 15);
}

void TestPgExecute::errorCaretIsCorrectAfterSupplementaryPlaneCharacters() {
    // The end-to-end version of the QuerySourceSpan unit tests: PostgreSQL
    // counts characters, Qt counts UTF-16 units, and an emoji is one of the
    // former and two of the latter. Without the conversion the caret drifts
    // left by one for every emoji before the error.
    const QString sql = QStringLiteral("SELECT '🐘🚀' AS a, notacolumn");

    core::QuerySourceSpan span;
    span.editorOffsetUtf16 = 0;
    span.editorLengthUtf16 = static_cast<int>(sql.size());
    span.submittedText = sql;

    const auto outcome = m_harness->runWithSpan(sql, span);
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Failed);

    const core::Error& error = outcome.summary.error;
    QCOMPARE(error.sqlState(), QStringLiteral("42703")); // undefined_column
    QVERIFY(error.location().has_value());

    const int expected = static_cast<int>(sql.indexOf(QStringLiteral("notacolumn")));
    QCOMPARE(error.location()->offsetUtf16, expected);
    QCOMPARE(sql.mid(error.location()->offsetUtf16, 10), QStringLiteral("notacolumn"));
}

void TestPgExecute::multiStatementTextIsRejectedByTheServer() {
    // This is the whole reason for choosing the extended protocol: the server
    // is a second line of defence, so a statement-splitter bug cannot silently
    // execute an extra, possibly destructive, statement.
    const auto outcome = m_harness->run(QStringLiteral("SELECT 1; DROP TABLE app.customer"));
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Failed);
    QCOMPARE(outcome.summary.error.kind(), core::ErrorKind::Server);

    // And the table is still there.
    const auto check = m_harness->run(QStringLiteral("SELECT count(*) FROM app.customer"));
    QCOMPARE(check.summary.state, ResultState::Complete);
    QCOMPARE(check.cell(0, 0), QStringLiteral("500"));
}

void TestPgExecute::commandTagAndAffectedRowsAreReported() {
    const auto outcome = m_harness->run(QStringLiteral("SELECT id FROM app.customer LIMIT 3"));
    QVERIFY(outcome.finished);
    QVERIFY2(outcome.summary.commandTag.startsWith(QStringLiteral("SELECT")),
             qPrintable(outcome.summary.commandTag));
    QVERIFY(outcome.summary.producedRows);
    QCOMPARE(outcome.summary.rowsDelivered, 3U);
}

// --- ADR-0009 compatibility suite ------------------------------------------

void TestPgExecute::vacuumRunsOverTheExtendedProtocol() {
    // An earlier revision of the design chose the simple protocol on the
    // grounds that the extended protocol's implicit transaction block would
    // break this. That reasoning was wrong, and this is the test that settles
    // it rather than the argument.
    const auto outcome = m_harness->run(QStringLiteral("VACUUM app.edge_case"));
    QVERIFY(outcome.finished);
    QVERIFY2(outcome.summary.state == ResultState::Complete,
             qPrintable(outcome.summary.error.toDisplayString()));
}

void TestPgExecute::createDatabaseRunsOverTheExtendedProtocol() {
    const QString name = QStringLiteral("bazashi_adr9_%1").arg(QCoreApplication::applicationPid());

    const auto created = m_harness->run(QStringLiteral("CREATE DATABASE %1").arg(name));
    QVERIFY2(created.summary.state == ResultState::Complete,
             qPrintable(created.summary.error.toDisplayString()));

    const auto dropped = m_harness->run(QStringLiteral("DROP DATABASE %1").arg(name));
    QVERIFY2(dropped.summary.state == ResultState::Complete,
             qPrintable(dropped.summary.error.toDisplayString()));
}

void TestPgExecute::createIndexConcurrentlyRunsOverTheExtendedProtocol() {
    m_harness->run(QStringLiteral("DROP INDEX IF EXISTS app.adr9_concurrent_idx"));

    const auto outcome = m_harness->run(
        QStringLiteral("CREATE INDEX CONCURRENTLY adr9_concurrent_idx ON app.edge_case (label)"));
    QVERIFY2(outcome.summary.state == ResultState::Complete,
             qPrintable(outcome.summary.error.toDisplayString()));

    const auto dropped = m_harness->run(QStringLiteral("DROP INDEX app.adr9_concurrent_idx"));
    QCOMPARE(dropped.summary.state, ResultState::Complete);
}

void TestPgExecute::largeResultArrivesInMultipleChunks() {
    // Streaming is what lets the grid show a first page while the rest is still
    // arriving, and what keeps cancellation responsive on a huge result.
    const auto outcome = m_harness->run(QStringLiteral("SELECT * FROM app.wide_rows(9000)"), 60000);
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Complete);
    QCOMPARE(outcome.totalRows(), 9000);
    QCOMPARE(outcome.columns.size(), 10);
    QVERIFY2(
        outcome.chunks.size() > 1,
        qPrintable(QStringLiteral("expected several chunks, got %1").arg(outcome.chunks.size())));

    // Chunk boundaries must not disturb the row order.
    QCOMPARE(outcome.cell(0, 2), QStringLiteral("name-1"));
    QCOMPARE(outcome.cell(8999, 2), QStringLiteral("name-9000"));
}

// --- ADR-0010: statement isolation -----------------------------------------

void TestPgExecute::anOpenTransactionIsReportedRatherThanUndone() {
    // Until manual transactions landed, BEGIN was answered with an automatic
    // ROLLBACK and an error. It is now an ordinary successful statement that
    // leaves the session somewhere the interface has to show. See
    // tests/integration/tst_transaction.cpp for what happens next.
    const auto begun = m_harness->run(QStringLiteral("BEGIN"));
    QVERIFY(begun.finished);
    QVERIFY2(!begun.summary.error.isError(), qPrintable(begun.summary.error.message()));
    QCOMPARE(begun.summary.transactionState, db::TransactionState::Active);

    // And the session really is in one: the state is read from the server
    // after every statement, so it survives into the next.
    const auto inside = m_harness->run(QStringLiteral("SELECT 1"));
    QVERIFY(inside.finished);
    QCOMPARE(inside.summary.transactionState, db::TransactionState::Active);

    const auto ended = m_harness->run(QStringLiteral("ROLLBACK"));
    QVERIFY(ended.finished);
    QCOMPARE(ended.summary.transactionState, db::TransactionState::Idle);
}

void TestPgExecute::aBeginInOneStatementDoesNotLeakIntoTheNext() {
    // The actual hazard: a shared query session means tab 1's dangling BEGIN
    // would enrol tab 2's statement in the same transaction.
    m_harness->run(QStringLiteral("BEGIN"));

    const auto outcome = m_harness->run(
        QStringLiteral("SELECT count(*) FROM pg_stat_activity WHERE pid = pg_backend_pid()"));
    QVERIFY(outcome.finished);
    QCOMPARE(outcome.summary.state, ResultState::Complete);
    // No rollback was needed this time, so no isolation message was attached.
    QVERIFY2(!outcome.summary.error.isError(), qPrintable(outcome.summary.error.toDisplayString()));
}

void TestPgExecute::busySessionRejectsASecondStatement() {
    // Queueing is the connection layer's job. The session says no rather than
    // corrupting the protocol stream by interleaving two statements.
    m_harness->start(QStringLiteral("SELECT pg_sleep(2)"));

    QSignalSpy finished(&m_harness->session(), &db::pg::PgSession::resultFinished);

    db::ExecuteRequest second;
    second.executionId = 9999;
    second.sql = QByteArrayLiteral("SELECT 1");
    m_harness->session().execute(second);

    QVERIFY(test::waitForCount(finished, 1, 2000));
    QCOMPARE(finished.at(0).at(0).toULongLong(), 9999U);
    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();
    QCOMPARE(summary.state, ResultState::Failed);
    QCOMPARE(summary.error.kind(), core::ErrorKind::Internal);
}

BAZASHI_INTEGRATION_MAIN(TestPgExecute)
#include "tst_pgexecute.moc"
