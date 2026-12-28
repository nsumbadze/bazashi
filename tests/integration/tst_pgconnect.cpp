// SPDX-License-Identifier: GPL-3.0-or-later
//
// The connect half of the reactor: PQconnectStartParams driven by PQconnectPoll,
// our own deadline, capability discovery, and teardown from every state.

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

#include "PgSessionHarness.h"
#include "PgTestFixture.h"
#include "core/Error.h"
#include "db/pg/PgConnectDiagnosis.h"
#include "db/pg/PgSession.h"
#include "support/TestSupport.h"

using namespace bazashi;
using bazashi::db::pg::PgSession;

class TestPgConnect : public QObject {
    Q_OBJECT

private slots:
    void opensAndDiscoversCapabilities();
    void encryptionIsWhatTheServerSaysItIs();
    void openingAReadOnlySessionSucceeds();
    void refusedConnectionReportsNoSqlStateButANextAction();
    void unknownHostIsReportedClearly();
    void wrongPasswordIsReportedClearly();
    void aMissingDatabaseIsNamedRatherThanBlamedOnTheCredentials();
    void aMissingRoleSendsTheUserToTheUserName();
    void ourOwnDeadlineFiresBecauseLibpqIgnoresConnectTimeout();
    void closingMidConnectIsSafeAndSilent();
    void openingAnAlreadyOpenSessionIsRejected();
    void reopeningAfterFailureWorks();
};

void TestPgConnect::opensAndDiscoversCapabilities() {
    PgSession session;
    QSignalSpy opened(&session, &PgSession::opened);
    QSignalSpy failed(&session, &PgSession::openFailed);

    session.open(test::configFromDsn(), test::passwordFromDsn());
    QVERIFY2(test::waitForCount(opened, 1),
             qPrintable(failed.isEmpty() ? QStringLiteral("timed out with no error")
                                         : failed.at(0).at(0).value<core::Error>().message()));
    QCOMPARE(failed.count(), 0);
    QCOMPARE(session.state(), PgSession::State::Idle);

    const db::Capabilities capabilities = session.capabilities();
    // 13 is the declared minimum server; anything older means the fixture is
    // not what the suite claims to be testing against.
    QVERIFY2(capabilities.serverVersionNum >= 130000,
             qPrintable(QStringLiteral("server version %1").arg(capabilities.serverVersionNum)));
    QVERIFY(capabilities.libpqVersionNum >= 140000);
    QCOMPARE(capabilities.clientEncoding, QStringLiteral("UTF8"));
    // Discovered from SHOW max_identifier_length, not assumed.
    QCOMPARE(capabilities.maxIdentifierLength, 63);
    QCOMPARE(capabilities.asyncCancel, BAZASHI_LIBPQ_ASYNC_CANCEL != 0);
    QCOMPARE(capabilities.chunkedRows, BAZASHI_LIBPQ_CHUNK_MODE != 0);

    QSignalSpy closed(&session, &PgSession::closed);
    session.close();
    QCOMPARE(closed.count(), 1);
    QCOMPARE(session.state(), PgSession::State::Disconnected);
}

void TestPgConnect::encryptionIsWhatTheServerSaysItIs() {
    test::SessionHarness harness;
    QVERIFY2(harness.open(), qPrintable(harness.openError().toDisplayString()));
    const auto outcome = harness.run(QStringLiteral(
        "SELECT ssl FROM pg_catalog.pg_stat_ssl WHERE pid = pg_catalog.pg_backend_pid()"));
    QCOMPARE(outcome.totalRows(), 1);
    QCOMPARE(harness.session().capabilities().encryption,
             outcome.cell(0, 0) == QStringLiteral("t") ? db::Encryption::Tls
                                                       : db::Encryption::None);
}

void TestPgConnect::openingAReadOnlySessionSucceeds() {
    // Reaching Idle proves the SET SESSION CHARACTERISTICS setup step ran
    // without error; that writes actually fail with 25006 is asserted by the
    // execution tests, on the public path, from the server.
    db::ConnectionConfig config = test::configFromDsn();
    config.readOnly = true;

    PgSession session;
    QSignalSpy opened(&session, &PgSession::opened);
    QSignalSpy failed(&session, &PgSession::openFailed);

    session.open(config, test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1));
    QCOMPARE(failed.count(), 0);
    QCOMPARE(session.state(), PgSession::State::Idle);
}

void TestPgConnect::refusedConnectionReportsNoSqlStateButANextAction() {
    db::ConnectionConfig config = test::configFromDsn();
    config.port = 1; // Nothing listens here.

    PgSession session;
    QSignalSpy failed(&session, &PgSession::openFailed);

    session.open(config, test::passwordFromDsn());
    QVERIFY(test::waitForCount(failed, 1));

    const auto error = failed.at(0).at(0).value<core::Error>();
    QCOMPARE(error.kind(), core::ErrorKind::Connection);
    // A connection that never reached a backend has no SQLSTATE. Inventing one
    // would make the status strip claim a precision the failure does not have.
    QVERIFY2(error.sqlState().isEmpty(), qPrintable(error.sqlState()));
    QVERIFY(!error.message().isEmpty());
    QVERIFY2(!error.nextAction().isEmpty(), "every error must say what to do next");
    // "Could not connect" is not a diagnosis. libpq's own sentence is kept as
    // the detail, and it is what the classifier reads, so this asserts the
    // whole path from the socket to the words on screen.
    QCOMPARE(db::pg::classifyConnectFailure(error.detail()),
             db::pg::ConnectFailure::ConnectionRefused);
    QVERIFY2(error.message().contains(QStringLiteral("Nothing is listening")),
             qPrintable(error.message()));
    QCOMPARE(session.state(), PgSession::State::Failed);
}

void TestPgConnect::unknownHostIsReportedClearly() {
    db::ConnectionConfig config = test::configFromDsn();
    config.host = QStringLiteral("bazashi-no-such-host.invalid");

    PgSession session;
    QSignalSpy failed(&session, &PgSession::openFailed);

    session.open(config, test::passwordFromDsn());
    QVERIFY(test::waitForCount(failed, 1, 15000));

    const auto error = failed.at(0).at(0).value<core::Error>();
    QCOMPARE(error.kind(), core::ErrorKind::Connection);
    QVERIFY(!error.nextAction().isEmpty());
    QCOMPARE(db::pg::classifyConnectFailure(error.detail()), db::pg::ConnectFailure::HostNotFound);
    QVERIFY2(error.message().contains(config.host), qPrintable(error.message()));
}

void TestPgConnect::wrongPasswordIsReportedClearly() {
    PgSession session;
    QSignalSpy failed(&session, &PgSession::openFailed);
    QSignalSpy opened(&session, &PgSession::opened);

    session.open(test::configFromDsn(), test::uniqueTestPassword());

    // A server configured for trust authentication would accept anything, so
    // this asserts on whichever outcome the fixture produces rather than
    // pretending to know. The fixture uses scram-sha-256, so the failure path
    // is the one normally taken.
    QVERIFY(test::waitForCount(failed, 1) || opened.count() == 1);
    if (failed.count() == 1) {
        const auto error = failed.at(0).at(0).value<core::Error>();
        QCOMPARE(error.kind(), core::ErrorKind::Connection);
        QVERIFY(!error.nextAction().isEmpty());
        QCOMPARE(db::pg::classifyConnectFailure(error.detail()),
                 db::pg::ConnectFailure::PasswordRejected);
        // The user is named, because a password failure and a misspelled user
        // name are the same message from the server and the person reading it
        // has to be told that.
        QVERIFY2(error.message().contains(test::configFromDsn().user), qPrintable(error.message()));
        QVERIFY(error.nextAction().contains(QStringLiteral("user name")));
    }
}

void TestPgConnect::aMissingDatabaseIsNamedRatherThanBlamedOnTheCredentials() {
    // This one the server answers after authentication succeeded, so a client
    // that says "check your credentials" here is sending the user to look at
    // the one thing that was demonstrably fine.
    db::ConnectionConfig config = test::configFromDsn();
    config.database = QStringLiteral("bazashi_no_such_database");

    PgSession session;
    QSignalSpy failed(&session, &PgSession::openFailed);

    session.open(config, test::passwordFromDsn());
    QVERIFY(test::waitForCount(failed, 1));

    const auto error = failed.at(0).at(0).value<core::Error>();
    QCOMPARE(error.kind(), core::ErrorKind::Connection);
    QCOMPARE(db::pg::classifyConnectFailure(error.detail()),
             db::pg::ConnectFailure::DatabaseNotFound);
    QVERIFY2(error.message().contains(config.database), qPrintable(error.message()));
    QVERIFY2(!error.nextAction().contains(QStringLiteral("password"), Qt::CaseInsensitive),
             qPrintable(error.nextAction()));
}

void TestPgConnect::aMissingRoleSendsTheUserToTheUserName() {
    // PostgreSQL does not distinguish a nonexistent role from a wrong password
    // on the wire when password authentication is in use -- the DETAIL naming
    // the role stays in the server log. Whichever of the two the fixture
    // produces, the advice has to mention the user name, or this is ten
    // minutes spent retyping a password that was never the problem.
    db::ConnectionConfig config = test::configFromDsn();
    config.user = QStringLiteral("bazashi_no_such_role");

    PgSession session;
    QSignalSpy failed(&session, &PgSession::openFailed);

    session.open(config, test::passwordFromDsn());
    QVERIFY(test::waitForCount(failed, 1));

    const auto error = failed.at(0).at(0).value<core::Error>();
    QCOMPARE(error.kind(), core::ErrorKind::Connection);

    const db::pg::ConnectFailure cause = db::pg::classifyConnectFailure(error.detail());
    QVERIFY2(cause == db::pg::ConnectFailure::PasswordRejected ||
                 cause == db::pg::ConnectFailure::RoleNotFound,
             db::pg::toString(cause));
    QVERIFY2(error.message().contains(config.user), qPrintable(error.message()));
    QVERIFY2(error.nextAction().contains(QStringLiteral("user name")),
             qPrintable(error.nextAction()));
}

void TestPgConnect::ourOwnDeadlineFiresBecauseLibpqIgnoresConnectTimeout() {
    // libpq ignores connect_timeout when the connection is driven with
    // PQconnectPoll, so if our QTimer were missing this would hang until the
    // TCP stack gave up -- minutes, not milliseconds.
    test::SilentTcpServer silent;
    QVERIFY(silent.isListening());

    db::ConnectionConfig config = test::configFromDsn();
    config.host = QStringLiteral("127.0.0.1");
    config.port = silent.port();
    config.connectTimeout = std::chrono::milliseconds(400);

    PgSession session;
    QSignalSpy failed(&session, &PgSession::openFailed);

    QElapsedTimer elapsed;
    elapsed.start();
    session.open(config, test::passwordFromDsn());
    QVERIFY2(test::waitForCount(failed, 1, 5000), "the connect deadline did not fire");

    const auto error = failed.at(0).at(0).value<core::Error>();
    QCOMPARE(error.kind(), core::ErrorKind::Connection);
    QVERIFY2(error.message().contains(QStringLiteral("timed out")), qPrintable(error.message()));
    QVERIFY(!error.nextAction().isEmpty());
    QCOMPARE(session.state(), PgSession::State::Failed);

    // Generous upper bound: the point is that the deadline fires at all, not
    // that it fires within a particular millisecond on a loaded runner.
    QVERIFY2(elapsed.elapsed() < 4000,
             qPrintable(QStringLiteral("took %1 ms").arg(elapsed.elapsed())));
}

void TestPgConnect::closingMidConnectIsSafeAndSilent() {
    // This is what happens when a user quits while a slow server is still
    // handshaking. Nothing may crash, and no failure may be reported for a
    // connection the user themselves abandoned.
    test::SilentTcpServer silent;
    QVERIFY(silent.isListening());

    db::ConnectionConfig config = test::configFromDsn();
    config.host = QStringLiteral("127.0.0.1");
    config.port = silent.port();
    config.connectTimeout = std::chrono::seconds(30);

    PgSession session;
    QSignalSpy failed(&session, &PgSession::openFailed);
    QSignalSpy closed(&session, &PgSession::closed);

    session.open(config, test::passwordFromDsn());
    QCOMPARE(session.state(), PgSession::State::Connecting);

    session.close();
    QCOMPARE(session.state(), PgSession::State::Disconnected);
    QCOMPARE(closed.count(), 1);

    // The deadline must have been cancelled with the connection; if it had not
    // been, a spurious failure would arrive later.
    QTest::qWait(600);
    QCOMPARE(failed.count(), 0);
}

void TestPgConnect::openingAnAlreadyOpenSessionIsRejected() {
    PgSession session;
    QSignalSpy opened(&session, &PgSession::opened);
    session.open(test::configFromDsn(), test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1));

    QSignalSpy failed(&session, &PgSession::openFailed);
    session.open(test::configFromDsn(), test::passwordFromDsn());
    QCOMPARE(failed.count(), 1);
    QCOMPARE(failed.at(0).at(0).value<core::Error>().kind(), core::ErrorKind::Internal);
    // The existing connection must survive being asked to open again.
    QCOMPARE(session.state(), PgSession::State::Idle);
}

void TestPgConnect::reopeningAfterFailureWorks() {
    PgSession session;

    db::ConnectionConfig bad = test::configFromDsn();
    bad.port = 1;

    QSignalSpy failed(&session, &PgSession::openFailed);
    session.open(bad, test::passwordFromDsn());
    QVERIFY(test::waitForCount(failed, 1));
    QCOMPARE(session.state(), PgSession::State::Failed);

    // A failed session is reusable. Forcing callers to construct a new one
    // would make "retry" a different code path from "connect", which is how
    // retry paths end up untested.
    QSignalSpy opened(&session, &PgSession::opened);
    session.open(test::configFromDsn(), test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1));
    QCOMPARE(session.state(), PgSession::State::Idle);
}

BAZASHI_INTEGRATION_MAIN(TestPgConnect)
#include "tst_pgconnect.moc"
