// SPDX-License-Identifier: GPL-3.0-or-later
//
// Manual transactions, against a real server.
//
// The reason this file exists rather than a unit test: every claim here is
// about what PostgreSQL does, not about what we think it does. Whether a
// failed statement poisons the transaction, whether COMMIT after an error is
// really a rollback, and whether a read-only connection can be talked into a
// writable transaction with `BEGIN READ WRITE` are all server behaviour, and
// guessing at any of them would be how the read-only guarantee quietly stops
// being one.

#include <QCoreApplication>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <memory>

#include "PgTestFixture.h"
#include "app/Connection.h"
#include "db/api/TransactionState.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

core::QuerySourceSpan wholeBuffer(const QString& sql) {
    core::QuerySourceSpan span;
    span.submittedText = sql;
    span.editorLengthUtf16 = static_cast<int>(sql.size());
    return span;
}

} // namespace

class TestTransaction : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aStatementOutsideATransactionLeavesTheSessionIdle();
    void beginOpensATransactionTheServerConfirms();
    void rollbackUndoesTheWorkAndClosesTheTransaction();
    void commitMakesTheWorkDurable();
    void aFailedStatementPoisonsTheTransactionUntilItIsRolledBack();
    void commitOnAFailedTransactionIsReportedHonestly();
    void endingATransactionWithNoneOpenDoesNothing();
    void twoTabsShareOneTransactionBecauseTheyShareOneSession();
    void aReadOnlyConnectionCannotBeTalkedIntoAWritableTransaction();
    void aReadOnlyConnectionStillReAssertsItsGucOnceIdleAgain();
    void oneStatementCannotLeaveTheReadOnlyTransaction_data();
    void oneStatementCannotLeaveTheReadOnlyTransaction();
    void aSettingOutlivesTheReadOnlyWrapper();

private:
    std::unique_ptr<app::Connection> open(bool readOnly = false);
    /// Runs one statement and returns its summary, waiting for completion.
    db::CommandSummary run(app::Connection& connection, const QString& sql);
    [[nodiscard]] static QString table();
};

QString TestTransaction::table() {
    // One table per test function: these tests write, and a shared table would
    // make each of them depend on the order the others ran in.
    return QStringLiteral("app.txn_%1").arg(QString::fromUtf8(QTest::currentTestFunction()));
}

void TestTransaction::init() {
    // The pattern form, not the zero-argument overload: that one arrived in
    // Qt 6.8 and this project supports 6.4. It also scopes the check to the
    // warnings that matter here -- thread affinity and object lifetime.
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestTransaction::cleanup() {
    // Dropped through a connection of its own, so a poisoned transaction on the
    // connection under test cannot stop the cleanup.
    auto connection = open();
    if (connection) {
        run(*connection, QStringLiteral("DROP TABLE IF EXISTS %1").arg(table()));
    }
}

std::unique_ptr<app::Connection> TestTransaction::open(bool readOnly) {
    db::ConnectionConfig config = test::configFromDsn();
    config.readOnly = readOnly;
    auto connection = std::make_unique<app::Connection>(config);

    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    if (!test::waitForCount(opened, 1, 15000)) {
        return nullptr;
    }
    return connection;
}

db::CommandSummary TestTransaction::run(app::Connection& connection, const QString& sql) {
    db::CommandSummary summary;
    QSignalSpy finished(&connection, &app::Connection::resultFinished);
    const quint64 id = connection.execute(sql, wholeBuffer(sql));
    if (!test::waitForCount(finished, 1, 15000)) {
        return summary;
    }
    for (const QList<QVariant>& call : finished) {
        if (call.at(0).value<quint64>() == id) {
            summary = call.at(1).value<db::CommandSummary>();
        }
    }
    return summary;
}

void TestTransaction::aStatementOutsideATransactionLeavesTheSessionIdle() {
    auto connection = open();
    QVERIFY(connection);
    QCOMPARE(run(*connection, QStringLiteral("SELECT 1")).transactionState,
             db::TransactionState::Idle);
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
}

void TestTransaction::beginOpensATransactionTheServerConfirms() {
    auto connection = open();
    QVERIFY(connection);
    QSignalSpy changed(connection.get(), &app::Connection::transactionStateChanged);

    const db::CommandSummary summary = run(*connection, QStringLiteral("BEGIN"));
    QVERIFY(!summary.error.isError());
    QCOMPARE(summary.transactionState, db::TransactionState::Active);
    QCOMPARE(connection->transactionState(), db::TransactionState::Active);

    // The signal is what every indicator hangs off; a state that changed
    // without announcing it would leave the interface saying "idle".
    QVERIFY(test::waitForCount(changed, 1, 5000));
    QCOMPARE(changed.at(0).at(0).value<db::TransactionState>(), db::TransactionState::Active);

    static_cast<void>(run(*connection, QStringLiteral("ROLLBACK")));
}

void TestTransaction::rollbackUndoesTheWorkAndClosesTheTransaction() {
    auto connection = open();
    QVERIFY(connection);

    QVERIFY(
        !run(*connection, QStringLiteral("CREATE TABLE %1 (n int)").arg(table())).error.isError());
    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());
    QVERIFY(!run(*connection, QStringLiteral("INSERT INTO %1 VALUES (1)").arg(table()))
                 .error.isError());
    QCOMPARE(connection->transactionState(), db::TransactionState::Active);

    // Through the command, not by typing ROLLBACK: this is the path the
    // toolbar and the palette use.
    QVERIFY(connection->rollback() != 0);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    QVERIFY(test::waitForCount(finished, 1, 15000));
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);

    const db::CommandSummary count =
        run(*connection, QStringLiteral("SELECT count(*) FROM %1").arg(table()));
    QVERIFY(!count.error.isError());
    QCOMPARE(count.commandTag, QStringLiteral("SELECT 1"));
}

void TestTransaction::commitMakesTheWorkDurable() {
    auto connection = open();
    QVERIFY(connection);

    QVERIFY(
        !run(*connection, QStringLiteral("CREATE TABLE %1 (n int)").arg(table())).error.isError());
    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());
    QVERIFY(!run(*connection, QStringLiteral("INSERT INTO %1 VALUES (7)").arg(table()))
                 .error.isError());

    QVERIFY(connection->commit() != 0);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    QVERIFY(test::waitForCount(finished, 1, 15000));
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);

    // Read back from a *different* connection: reading it back from the one
    // that wrote it would pass even if the commit never happened.
    auto observer = open();
    QVERIFY(observer);
    QString value;
    QObject::connect(
        observer.get(),
        &app::Connection::rowsChunk,
        this,
        [&value](quint64, const db::ResultChunkPtr& chunk) { value = chunk->value(0, 0).text; });
    QVERIFY(!run(*observer, QStringLiteral("SELECT n FROM %1").arg(table())).error.isError());
    QCOMPARE(value, QStringLiteral("7"));
}

void TestTransaction::aFailedStatementPoisonsTheTransactionUntilItIsRolledBack() {
    // Failed is a state of its own because PostgreSQL rejects everything but
    // ROLLBACK from here. Showing it as merely "in a transaction" would leave
    // the user pressing Commit and being told 25P02 for their trouble.
    auto connection = open();
    QVERIFY(connection);

    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());
    QVERIFY(run(*connection, QStringLiteral("SELECT no_such_column")).error.isError());
    QCOMPARE(connection->transactionState(), db::TransactionState::Failed);

    const db::CommandSummary blocked = run(*connection, QStringLiteral("SELECT 1"));
    QVERIFY(blocked.error.isError());
    QVERIFY2(blocked.error.sqlState() == QStringLiteral("25P02"),
             qPrintable(blocked.error.sqlState()));
    QCOMPARE(connection->transactionState(), db::TransactionState::Failed);

    QVERIFY(connection->rollback() != 0);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    QVERIFY(test::waitForCount(finished, 1, 15000));
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
    QVERIFY(!run(*connection, QStringLiteral("SELECT 1")).error.isError());
}

void TestTransaction::commitOnAFailedTransactionIsReportedHonestly() {
    // PostgreSQL turns COMMIT into a rollback here and says so in the tag. The
    // interface has to be able to repeat that rather than report success.
    auto connection = open();
    QVERIFY(connection);

    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());
    QVERIFY(run(*connection, QStringLiteral("SELECT no_such_column")).error.isError());

    QVERIFY(connection->commit() != 0);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    QVERIFY(test::waitForCount(finished, 1, 15000));
    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();

    QCOMPARE(summary.commandTag, QStringLiteral("ROLLBACK"));
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
}

void TestTransaction::endingATransactionWithNoneOpenDoesNothing() {
    // Not "sends COMMIT and lets the server warn": a stray COMMIT would show
    // up as an execution in the status strip for something the user never did.
    auto connection = open();
    QVERIFY(connection);
    QCOMPARE(run(*connection, QStringLiteral("SELECT 1")).transactionState,
             db::TransactionState::Idle);

    QCOMPARE(connection->commit(), quint64{0});
    QCOMPARE(connection->rollback(), quint64{0});
}

void TestTransaction::twoTabsShareOneTransactionBecauseTheyShareOneSession() {
    // This is the honest consequence of one query session per connection, and
    // the reason the state is shown per connection rather than per tab. A test
    // pins it so it cannot become a surprise later.
    auto connection = open();
    QVERIFY(connection);

    QVERIFY(
        !run(*connection, QStringLiteral("CREATE TABLE %1 (n int)").arg(table())).error.isError());
    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());

    // A second "tab" is just another execution on the same connection.
    const db::CommandSummary fromOtherTab =
        run(*connection, QStringLiteral("INSERT INTO %1 VALUES (1)").arg(table()));
    QVERIFY(!fromOtherTab.error.isError());
    QCOMPARE(fromOtherTab.transactionState, db::TransactionState::Active);

    QVERIFY(connection->rollback() != 0);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    QVERIFY(test::waitForCount(finished, 1, 15000));

    auto observer = open();
    QVERIFY(observer);
    QString value;
    QObject::connect(
        observer.get(),
        &app::Connection::rowsChunk,
        this,
        [&value](quint64, const db::ResultChunkPtr& chunk) { value = chunk->value(0, 0).text; });
    QVERIFY(
        !run(*observer, QStringLiteral("SELECT count(*) FROM %1").arg(table())).error.isError());
    QCOMPARE(value, QStringLiteral("0"));
}

void TestTransaction::aReadOnlyConnectionCannotBeTalkedIntoAWritableTransaction() {
    // The attack this defends against: `default_transaction_read_only = on` is
    // a *default*, and BEGIN READ WRITE overrides it. Without the downgrade
    // that follows a transaction opening, manual transactions would have
    // quietly undone the read-only guarantee of ADR-0008.
    auto writer = open();
    QVERIFY(writer);
    QVERIFY(!run(*writer, QStringLiteral("CREATE TABLE %1 (n int)").arg(table())).error.isError());

    auto connection = open(true);
    QVERIFY(connection);

    const db::CommandSummary begun = run(*connection, QStringLiteral("BEGIN READ WRITE"));
    QVERIFY2(!begun.error.isError(), qPrintable(begun.error.message()));
    QCOMPARE(connection->transactionState(), db::TransactionState::Active);

    const db::CommandSummary write =
        run(*connection, QStringLiteral("INSERT INTO %1 VALUES (1)").arg(table()));
    QVERIFY2(write.error.isError(), "a read-only connection wrote inside BEGIN READ WRITE");
    QVERIFY2(write.error.sqlState() == QStringLiteral("25006"), qPrintable(write.error.sqlState()));

    // And it cannot be upgraded from inside either. `SET TRANSACTION READ
    // WRITE` succeeds -- PostgreSQL allows it, which is precisely why enforcing
    // once at BEGIN was not enough -- but the statement after it finds the
    // transaction read-only again.
    QVERIFY(connection->rollback() != 0);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    QVERIFY(test::waitForCount(finished, 1, 15000));

    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());
    static_cast<void>(run(*connection, QStringLiteral("SET TRANSACTION READ WRITE")));
    const db::CommandSummary sneaked =
        run(*connection, QStringLiteral("INSERT INTO %1 VALUES (2)").arg(table()));
    QVERIFY2(sneaked.error.isError(),
             "SET TRANSACTION READ WRITE defeated the read-only connection");
    QVERIFY2(sneaked.error.sqlState() == QStringLiteral("25006"),
             qPrintable(sneaked.error.sqlState()));
}

void TestTransaction::aReadOnlyConnectionStillReAssertsItsGucOnceIdleAgain() {
    // The GUC is not re-asserted inside a transaction, because a plain SET
    // there is undone by the ROLLBACK anyway. It must come back the moment the
    // session is idle, or a `SET ... = off` typed inside a transaction would
    // survive it.
    auto writer = open();
    QVERIFY(writer);
    QVERIFY(!run(*writer, QStringLiteral("CREATE TABLE %1 (n int)").arg(table())).error.isError());

    auto connection = open(true);
    QVERIFY(connection);

    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());
    static_cast<void>(run(*connection, QStringLiteral("SET default_transaction_read_only = off")));
    QVERIFY(connection->rollback() != 0);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    QVERIFY(test::waitForCount(finished, 1, 15000));
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);

    const db::CommandSummary write =
        run(*connection, QStringLiteral("INSERT INTO %1 VALUES (1)").arg(table()));
    QVERIFY2(write.error.isError(), "read-only was lost after a transaction ended");
    QVERIFY2(write.error.sqlState() == QStringLiteral("25006"), qPrintable(write.error.sqlState()));
}

void TestTransaction::oneStatementCannotLeaveTheReadOnlyTransaction_data() {
    // Everything here is a single statement, so nothing between statements
    // can catch it. The first ends the transaction it started in and makes the
    // next one writable; the others try the one they are in.
    QTest::addColumn<QString>("body");
    QTest::newRow("commit first") << QStringLiteral(
        "COMMIT; SET TRANSACTION READ WRITE; INSERT INTO %1 VALUES (1); COMMIT;");
    QTest::newRow("rollback first") << QStringLiteral(
        "ROLLBACK; SET TRANSACTION READ WRITE; INSERT INTO %1 VALUES (1); COMMIT;");
    QTest::newRow("change the default first") << QStringLiteral(
        "SET default_transaction_read_only = off; COMMIT; INSERT INTO %1 VALUES (1); COMMIT;");
    QTest::newRow("no commit") << QStringLiteral(
        "SET TRANSACTION READ WRITE; INSERT INTO %1 VALUES (1);");
    QTest::newRow("set_config") << QStringLiteral(
        "PERFORM set_config('transaction_read_only', 'off', false); INSERT INTO %1 VALUES (1);");
}

void TestTransaction::oneStatementCannotLeaveTheReadOnlyTransaction() {
    QFETCH(const QString, body);
    const QString block = QStringLiteral("BEGIN %1 END").arg(body.arg(table()));
    const QString procedure = table() + QStringLiteral("_escape");
    auto writer = open();
    QVERIFY(writer);
    QVERIFY(!run(*writer, QStringLiteral("CREATE TABLE %1 (n int)").arg(table())).error.isError());
    QVERIFY(!run(*writer,
                 QStringLiteral("CREATE PROCEDURE %1() LANGUAGE plpgsql AS $body$ %2 $body$")
                     .arg(procedure, block))
                 .error.isError());

    auto connection = open(true);
    QVERIFY(connection);
    for (const QString& sql : {QStringLiteral("DO $body$ %1 $body$").arg(block),
                               QStringLiteral("CALL %1()").arg(procedure)}) {
        const db::CommandSummary escaped = run(*connection, sql);
        QVERIFY2(escaped.error.isError(), qPrintable(sql));
        QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
    }

    QString count;
    QObject::connect(
        writer.get(),
        &app::Connection::rowsChunk,
        this,
        [&count](quint64, const db::ResultChunkPtr& chunk) { count = chunk->value(0, 0).text; });
    QVERIFY(!run(*writer, QStringLiteral("SELECT count(*) FROM %1").arg(table())).error.isError());
    QCOMPARE(count, QStringLiteral("0"));
    QVERIFY(!run(*writer, QStringLiteral("DROP PROCEDURE %1").arg(procedure)).error.isError());
}

void TestTransaction::aSettingOutlivesTheReadOnlyWrapper() {
    // The wrapper commits. Rolling back would be just as safe and would undo
    // every SET the user typed.
    auto connection = open(true);
    QVERIFY(connection);
    QVERIFY(!run(*connection, QStringLiteral("SET application_name = 'kept'")).error.isError());

    QString value;
    QObject::connect(
        connection.get(),
        &app::Connection::rowsChunk,
        this,
        [&value](quint64, const db::ResultChunkPtr& chunk) { value = chunk->value(0, 0).text; });
    const db::CommandSummary shown = run(*connection, QStringLiteral("SHOW application_name"));
    QVERIFY(!shown.error.isError());
    QCOMPARE(value, QStringLiteral("kept"));
}

BAZASHI_INTEGRATION_MAIN(TestTransaction)
#include "tst_transaction.moc"
