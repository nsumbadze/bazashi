// SPDX-License-Identifier: GPL-3.0-or-later
//
// A session against a server that misbehaves on purpose.
//
// The integration suite asks what PostgreSQL does. This asks what the session
// does when the other end is not a well-behaved PostgreSQL: the one threat in
// SECURITY.md that a real server cannot be asked to play.

#include <QSignalSpy>
#include <QTest>

#include "db/api/Capabilities.h"
#include "db/pg/PgSession.h"
#include "support/FakePgServer.h"
#include "support/TestSupport.h"

using namespace bazashi;
using db::pg::PgSession;
using test::FakePgServer;

namespace {

/// Opens a session on `server` and forgets what opening it sent.
bool openSession(PgSession& session, FakePgServer& server, bool readOnly) {
    db::ConnectionConfig config = server.config();
    config.readOnly = readOnly;
    QSignalSpy opened(&session, &PgSession::opened);
    session.open(config, QString());
    const bool ok = test::waitForCount(opened, 1);
    server.statements.clear();
    return ok;
}

db::CommandSummary run(PgSession& session, const QByteArray& sql) {
    static quint64 id = 0;
    db::ExecuteRequest request;
    request.executionId = ++id;
    request.sql = sql;
    QSignalSpy finished(&session, &PgSession::resultFinished);
    session.execute(request);
    if (!test::waitForCount(finished, 1, 3000)) {
        db::CommandSummary summary;
        summary.error = core::Error(core::ErrorKind::Internal, QStringLiteral("never finished"));
        return summary;
    }
    return finished.at(0).at(1).value<db::CommandSummary>();
}

} // namespace

class TestPgSession : public QObject {
    Q_OBJECT

private slots:
    void init();
    void aServerAskingForThePasswordInTheClearDoesNotGetIt();
    void anUnencryptedConnectionIsReportedAsOne();
    void aReadOnlyStatementRunsInsideAReadOnlyTransaction();
    void aFailedReadOnlyStatementIsRolledBackAndKeepsItsError();
    void aTransactionTheUserOpensStaysOpen_data();
    void aTransactionTheUserOpensStaysOpen();
    void aWrapperThatWillNotEndClosesTheConnection();
    void aWritableConnectionIsNotWrapped();
    void aCopyNobodyAskedForClosesTheConnection_data();
    void aCopyNobodyAskedForClosesTheConnection();
    void anImportAnsweredWithTheWrongCopyClosesTheConnection_data();
    void anImportAnsweredWithTheWrongCopyClosesTheConnection();
};

void TestPgSession::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestPgSession::aServerAskingForThePasswordInTheClearDoesNotGetIt() {
    if (!db::Capabilities::forCompiledLibpq().requireAuth) {
        QSKIP("this libpq is older than 16 and has no require_auth");
    }
    const QString password = test::uniqueTestPassword();
    FakePgServer server;
    server.demandsCleartextPassword = true;

    PgSession session;
    QSignalSpy opened(&session, &PgSession::opened);
    QSignalSpy failed(&session, &PgSession::openFailed);
    session.open(server.config(), password);

    QVERIFY(test::waitForCount(failed, 1));
    QCOMPARE(opened.count(), 0);
    QCOMPARE(server.receivedPassword, QByteArray());

    const auto error = failed.at(0).at(0).value<core::Error>();
    QVERIFY2(error.nextAction().contains(QStringLiteral("scram-sha-256")),
             qPrintable(error.toDisplayString()));
    QVERIFY2(!error.toDisplayString().contains(password), "the error repeated the password");
}

void TestPgSession::anUnencryptedConnectionIsReportedAsOne() {
    FakePgServer server;
    db::ConnectionConfig config = server.config();
    // `prefer` against a server that declines: the case where nothing else
    // would tell the user that TLS did not happen.
    config.sslMode = db::SslMode::Prefer;

    PgSession session;
    QSignalSpy opened(&session, &PgSession::opened);
    session.open(config, QString());
    QVERIFY(test::waitForCount(opened, 1));
    const auto capabilities = opened.at(0).at(0).value<db::Capabilities>();
    QCOMPARE(capabilities.encryption, db::Encryption::None);
}

void TestPgSession::aReadOnlyStatementRunsInsideAReadOnlyTransaction() {
    // A DO block outside a transaction may COMMIT and start another one, which
    // it can make writable. Inside one, that COMMIT is an error -- so what has
    // to be true is that there is one, and that it is ours to end.
    FakePgServer server;
    PgSession session;
    QVERIFY(openSession(session, server, true));

    const QByteArray block("DO $$ BEGIN COMMIT; END $$");
    const db::CommandSummary done = run(session, block);
    QVERIFY2(!done.error.isError(), qPrintable(done.error.message()));
    QCOMPARE(server.statements,
             QStringList({QStringLiteral("SET default_transaction_read_only = on"),
                          QStringLiteral("BEGIN READ ONLY"),
                          QString::fromUtf8(block),
                          QStringLiteral("COMMIT")}));
    // The user ran one statement, and is told about that one.
    QCOMPARE(done.commandTag, QStringLiteral("DO"));
    QVERIFY(!done.multipleResults);
    QCOMPARE(done.transactionState, db::TransactionState::Idle);
    QCOMPARE(session.state(), PgSession::State::Idle);
}

void TestPgSession::aFailedReadOnlyStatementIsRolledBackAndKeepsItsError() {
    FakePgServer server;
    server.onStatement = [&server](const QByteArray& sql) -> std::optional<QByteArray> {
        if (!sql.startsWith("DO")) {
            return std::nullopt;
        }
        server.transactionStatus = 'E';
        return FakePgServer::errorResponse("2D000", "invalid transaction termination");
    };
    PgSession session;
    QVERIFY(openSession(session, server, true));

    const db::CommandSummary failed = run(session, "DO $$ BEGIN COMMIT; END $$");
    QCOMPARE(failed.error.sqlState(), QStringLiteral("2D000"));
    QVERIFY2(failed.error.nextAction().contains(QStringLiteral("read-only")),
             qPrintable(failed.error.toDisplayString()));
    QCOMPARE(server.statements.last(), QStringLiteral("ROLLBACK"));
    QCOMPARE(failed.transactionState, db::TransactionState::Idle);
}

void TestPgSession::aTransactionTheUserOpensStaysOpen_data() {
    QTest::addColumn<QByteArray>("sql");
    QTest::addColumn<QByteArray>("tag");
    QTest::newRow("begin") << QByteArray("/* mine */ BEGIN READ WRITE") << QByteArray("BEGIN");
    QTest::newRow("start") << QByteArray("START TRANSACTION") << QByteArray("START TRANSACTION");
}

void TestPgSession::aTransactionTheUserOpensStaysOpen() {
    QFETCH(const QByteArray, sql);
    QFETCH(const QByteArray, tag);
    FakePgServer server;
    server.onStatement = [&](const QByteArray& statement) -> std::optional<QByteArray> {
        return statement == sql ? std::optional(FakePgServer::commandComplete(tag)) : std::nullopt;
    };
    PgSession session;
    QVERIFY(openSession(session, server, true));

    const db::CommandSummary begun = run(session, sql);
    QVERIFY2(!begun.error.isError(), qPrintable(begun.error.message()));
    QCOMPARE(begun.transactionState, db::TransactionState::Active);
    // Whatever mode they asked for, it is read-only before anything else runs.
    QCOMPARE(server.statements.last(), QStringLiteral("SET TRANSACTION READ ONLY"));

    // And while it is open nothing is wrapped: it is their transaction.
    server.statements.clear();
    static_cast<void>(run(session, "SELECT 1"));
    QCOMPARE(
        server.statements,
        QStringList({QStringLiteral("SELECT 1"), QStringLiteral("SET TRANSACTION READ ONLY")}));
    server.statements.clear();
    const db::CommandSummary ended = run(session, "COMMIT");
    QCOMPARE(server.statements, QStringList({QStringLiteral("COMMIT")}));
    QCOMPARE(ended.transactionState, db::TransactionState::Idle);
}

void TestPgSession::aWrapperThatWillNotEndClosesTheConnection() {
    FakePgServer server;
    server.onStatement = [](const QByteArray& sql) -> std::optional<QByteArray> {
        return sql == "COMMIT" || sql == "ROLLBACK"
                   ? std::optional(FakePgServer::errorResponse("XX000", "no"))
                   : std::nullopt;
    };
    PgSession session;
    QVERIFY(openSession(session, server, true));
    QSignalSpy lost(&session, &PgSession::lost);
    const db::CommandSummary failed = run(session, "SELECT 1");
    QCOMPARE(failed.error.kind(), core::ErrorKind::Connection);
    QCOMPARE(lost.count(), 1);
    QCOMPARE(session.state(), PgSession::State::Failed);
}

void TestPgSession::aWritableConnectionIsNotWrapped() {
    FakePgServer server;
    PgSession session;
    QVERIFY(openSession(session, server, false));
    static_cast<void>(run(session, "SELECT 1"));
    QCOMPARE(server.statements, QStringList({QStringLiteral("SELECT 1")}));
}

void TestPgSession::aCopyNobodyAskedForClosesTheConnection_data() {
    QTest::addColumn<char>("type");
    QTest::newRow("in") << 'G';
    QTest::newRow("out") << 'H';
    QTest::newRow("both") << 'W';
}

void TestPgSession::aCopyNobodyAskedForClosesTheConnection() {
    // libpq answers PQgetResult with the same COPY result for ever, so a loop
    // waiting for null spins: the statement never finishes, and with it every
    // connection sharing the thread. Failing this is a timeout.
    QFETCH(const char, type);
    FakePgServer server;
    server.onStatement = [type](const QByteArray& sql) -> std::optional<QByteArray> {
        return sql == "SELECT 1" ? std::optional(FakePgServer::copyResponse(type)) : std::nullopt;
    };
    PgSession session;
    QVERIFY(openSession(session, server, false));
    QSignalSpy lost(&session, &PgSession::lost);

    const db::CommandSummary failed = run(session, "SELECT 1");
    QCOMPARE(failed.error.kind(), core::ErrorKind::Protocol);
    QCOMPARE(failed.state, db::ResultState::Failed);
    QCOMPARE(lost.count(), 1);
    QCOMPARE(session.state(), PgSession::State::Failed);
}

void TestPgSession::anImportAnsweredWithTheWrongCopyClosesTheConnection_data() {
    QTest::addColumn<char>("first");
    QTest::addColumn<char>("second");
    QTest::newRow("out at the start") << 'H' << 'H';
    QTest::newRow("both at the start") << 'W' << 'W';
    QTest::newRow("in again at the end") << 'G' << 'G';
    QTest::newRow("out at the end") << 'G' << 'H';
    QTest::newRow("both at the end") << 'G' << 'W';
}

void TestPgSession::anImportAnsweredWithTheWrongCopyClosesTheConnection() {
    QFETCH(const char, first);
    QFETCH(const char, second);
    FakePgServer server;
    int asked = 0;
    server.onStatement = [&](const QByteArray& sql) -> std::optional<QByteArray> {
        if (!sql.startsWith("COPY")) {
            return std::nullopt;
        }
        return FakePgServer::copyResponse(asked++ == 0 ? first : second);
    };
    PgSession session;
    QVERIFY(openSession(session, server, false));
    QSignalSpy finished(&session, &PgSession::copyFinished);
    QSignalSpy lost(&session, &PgSession::lost);
    connect(&session, &PgSession::copyWantsData, &session, [&session](quint64 id) {
        session.endCopyInput(id, QString());
    });

    session.runCopy(1, "COPY t (a) FROM STDIN");
    QVERIFY(test::waitForCount(finished, 1, 3000));
    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();
    QCOMPARE(summary.error.kind(), core::ErrorKind::Protocol);
    QCOMPARE(lost.count(), 1);
    QCOMPARE(session.state(), PgSession::State::Failed);
}

QTEST_GUILESS_MAIN(TestPgSession)
#include "tst_pgsession.moc"
