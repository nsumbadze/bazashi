// SPDX-License-Identifier: GPL-3.0-or-later
//
// Turning libpq's one string into a named cause. Every message below is a real
// one -- copied from PostgreSQL's source or from a failing connection -- because
// a classifier tested against invented strings only proves it can read what its
// author already wrote.

#include <QTest>

#include "db/pg/PgConnectDiagnosis.h"

using namespace bazashi::db::pg;

// QTest::addColumn needs a registered type, and a plain enum class is not one.
Q_DECLARE_METATYPE(bazashi::db::pg::ConnectFailure)

namespace {

/// What libpq wraps a backend's FATAL in before handing it to the client.
QString asLibpq(const QString& backendLine) {
    return QStringLiteral("connection to server at \"10.1.2.3\" (10.1.2.3), port 5432 "
                          "failed: %1")
        .arg(backendLine);
}

ConnectTarget target() {
    ConnectTarget value;
    value.host = QStringLiteral("10.1.2.3");
    value.port = 5432;
    value.user = QStringLiteral("analyst");
    value.database = QStringLiteral("warehouse");
    return value;
}

} // namespace

class TestConnectFailure : public QObject {
    Q_OBJECT

private slots:
    void classifies_data();
    void classifies();

    void everyCauseSaysWhatHappenedAndWhatToDo_data();
    void everyCauseSaysWhatHappenedAndWhatToDo();

    void aBlockedAddressIsNotReportedAsABadPassword();
    void anUnencryptedPgHbaRefusalSuggestsTls();
    void anEncryptedPgHbaRefusalDoesNotSuggestTls();
    void aRejectedPasswordAlsoWarnsAboutTheUserName();
    void missingRoleAndMissingDatabaseAreDifferentAnswers();
    void anUnrecognisedMessageIsKeptWordForWord();
    void anEmptyTargetStillProducesEnglish();
    void aTlsSocketFailureIsNotACertificateProblem();
    void causeNamesAreStable();
};

void TestConnectFailure::classifies_data() {
    QTest::addColumn<QString>("message");
    QTest::addColumn<ConnectFailure>("expected");

    // --- the backend answered and said why -------------------------------
    QTest::newRow("pg_hba: no entry")
        << asLibpq(QStringLiteral("FATAL:  no pg_hba.conf entry for host \"10.1.2.3\", user "
                                  "\"analyst\", database \"warehouse\", no encryption"))
        << ConnectFailure::HostNotAllowed;
    QTest::newRow("pg_hba: explicit reject")
        << asLibpq(QStringLiteral("FATAL:  pg_hba.conf rejects connection for host "
                                  "\"10.1.2.3\", user \"analyst\", database \"warehouse\", "
                                  "SSL encryption"))
        << ConnectFailure::HostNotAllowed;
    QTest::newRow("bad password")
        << asLibpq(QStringLiteral("FATAL:  password authentication failed for user \"analyst\""))
        << ConnectFailure::PasswordRejected;
    QTest::newRow("no password to send")
        << QStringLiteral("connection to server at \"10.1.2.3\", port 5432 failed: "
                          "fe_sendauth: no password supplied")
        << ConnectFailure::PasswordRequired;
    QTest::newRow("no role") << asLibpq(QStringLiteral("FATAL:  role \"analyst\" does not exist"))
                             << ConnectFailure::RoleNotFound;
    QTest::newRow("no database") << asLibpq(QStringLiteral(
                                        "FATAL:  database \"warehouse\" does not exist"))
                                 << ConnectFailure::DatabaseNotFound;
    QTest::newRow("database closed")
        << asLibpq(QStringLiteral(
               "FATAL:  database \"warehouse\" is not currently accepting connections"))
        << ConnectFailure::DatabaseNotAcceptingConnections;
    QTest::newRow("no CONNECT privilege")
        << asLibpq(QStringLiteral("FATAL:  permission denied for database \"warehouse\""))
        << ConnectFailure::PermissionDenied;
    QTest::newRow("server full") << asLibpq(
                                        QStringLiteral("FATAL:  sorry, too many clients already"))
                                 << ConnectFailure::TooManyConnections;
    QTest::newRow("slots reserved")
        << asLibpq(QStringLiteral("FATAL:  remaining connection slots are reserved for "
                                  "non-replication superuser connections"))
        << ConnectFailure::TooManyConnections;
    QTest::newRow("role connection limit")
        << asLibpq(QStringLiteral("FATAL:  too many connections for role \"analyst\""))
        << ConnectFailure::TooManyConnections;
    QTest::newRow("starting up") << asLibpq(QStringLiteral(
                                        "FATAL:  the database system is starting up"))
                                 << ConnectFailure::ServerStarting;
    QTest::newRow("shutting down")
        << asLibpq(QStringLiteral("FATAL:  the database system is shutting down"))
        << ConnectFailure::ServerShuttingDown;

    // --- TLS, which fails before any of the above could be said ----------
    QTest::newRow("no TLS at the server")
        << QStringLiteral("connection to server at \"10.1.2.3\", port 5432 failed: server "
                          "does not support SSL, but SSL was required")
        << ConnectFailure::TlsNotSupportedByServer;
    QTest::newRow("untrusted certificate") << QStringLiteral("SSL error: certificate verify failed")
                                           << ConnectFailure::TlsVerificationFailed;
    QTest::newRow("wrong certificate name")
        << QStringLiteral("server certificate for \"other.example\" does not match host name "
                          "\"10.1.2.3\"")
        << ConnectFailure::TlsVerificationFailed;
    QTest::newRow("unsupported auth method")
        << QStringLiteral("authentication method 10 not supported")
        << ConnectFailure::AuthMethodUnsupported;
    QTest::newRow("cleartext password refused")
        << QStringLiteral("connection to server at \"10.1.2.3\", port 5432 failed: "
                          "authentication method requirement \"!password\" failed: server "
                          "requested a cleartext password")
        << ConnectFailure::CleartextPasswordRefused;

    // --- the socket ------------------------------------------------------
    QTest::newRow("dns") << QStringLiteral(
                                "could not translate host name \"db.invalid\" to address: Name or "
                                "service not known")
                         << ConnectFailure::HostNotFound;
    QTest::newRow("nothing listening")
        << QStringLiteral("connection to server at \"10.1.2.3\", port 1 failed: Connection "
                          "refused\n\tIs the server running on that host and accepting TCP/IP "
                          "connections?")
        << ConnectFailure::ConnectionRefused;
    QTest::newRow("no route")
        << QStringLiteral("connection to server at \"10.1.2.3\", port 5432 failed: Network is "
                          "unreachable")
        << ConnectFailure::NetworkUnreachable;
    QTest::newRow("our own deadline")
        << QStringLiteral("Connecting to analyst@10.1.2.3:5432/warehouse timed out after 10 s.")
        << ConnectFailure::TimedOut;
    QTest::newRow("closed mid-handshake")
        << QStringLiteral("server closed the connection unexpectedly\n\tThis probably means "
                          "the server terminated abnormally before or while processing the "
                          "request.")
        << ConnectFailure::ConnectionClosedEarly;

    QTest::newRow("nothing we know")
        << QStringLiteral("something else entirely went wrong") << ConnectFailure::Unknown;
    QTest::newRow("empty") << QString() << ConnectFailure::Unknown;
}

void TestConnectFailure::classifies() {
    QFETCH(QString, message);
    QFETCH(ConnectFailure, expected);

    const ConnectFailure actual = classifyConnectFailure(message);
    QCOMPARE(QString::fromUtf8(toString(actual)), QString::fromUtf8(toString(expected)));
}

void TestConnectFailure::everyCauseSaysWhatHappenedAndWhatToDo_data() {
    classifies_data();
}

void TestConnectFailure::everyCauseSaysWhatHappenedAndWhatToDo() {
    QFETCH(QString, message);

    // Product principle 7, checked for every message the classifier has ever
    // been shown rather than for a hand-picked few. A cause added without its
    // two sentences fails here.
    const ConnectDiagnosis diagnosis = diagnoseConnectFailure(message, target());
    QVERIFY2(!diagnosis.summary.isEmpty(), "a diagnosis with no summary explains nothing");
    QVERIFY2(!diagnosis.nextAction.isEmpty(), "every error must say what to do next");
    if (diagnosis.failure != ConnectFailure::Unknown) {
        // Our sentences are ours to punctuate. libpq's are quoted verbatim and
        // are not, which is why this skips the unrecognised ones.
        QVERIFY2(diagnosis.summary.trimmed().endsWith(QLatin1Char('.')),
                 qPrintable(diagnosis.summary));
    }
}

void TestConnectFailure::aBlockedAddressIsNotReportedAsABadPassword() {
    // The failure this whole file exists for. "no pg_hba.conf entry" is the
    // server refusing the *address*; a user who reads it as a credential
    // problem retypes their password until they give up.
    const ConnectDiagnosis diagnosis = diagnoseConnectFailure(
        asLibpq(QStringLiteral("FATAL:  no pg_hba.conf entry for host \"10.1.2.3\", user "
                               "\"analyst\", database \"warehouse\", no encryption")),
        target());

    QCOMPARE(diagnosis.failure, ConnectFailure::HostNotAllowed);
    QVERIFY(diagnosis.summary.contains(QStringLiteral("pg_hba.conf")));
    QVERIFY(diagnosis.summary.contains(QStringLiteral("this address")));
    QVERIFY(diagnosis.summary.contains(QStringLiteral("analyst")));
    QVERIFY(diagnosis.summary.contains(QStringLiteral("warehouse")));
    QVERIFY2(!diagnosis.summary.contains(QStringLiteral("password"), Qt::CaseInsensitive),
             qPrintable(diagnosis.summary));
    QVERIFY(diagnosis.nextAction.contains(QStringLiteral("not a wrong password")));
}

void TestConnectFailure::anUnencryptedPgHbaRefusalSuggestsTls() {
    // A server whose only line for this address is `hostssl` refuses a plain
    // connection with the same sentence as one that has no line at all, and
    // that one the user can fix without an administrator.
    const ConnectDiagnosis diagnosis = diagnoseConnectFailure(
        asLibpq(QStringLiteral("FATAL:  no pg_hba.conf entry for host \"10.1.2.3\", user "
                               "\"analyst\", database \"warehouse\", no encryption")),
        target());

    QVERIFY(diagnosis.nextAction.contains(QStringLiteral("require")));
}

void TestConnectFailure::anEncryptedPgHbaRefusalDoesNotSuggestTls() {
    // TLS was already on, so suggesting it would send the user in a circle.
    const ConnectDiagnosis diagnosis = diagnoseConnectFailure(
        asLibpq(QStringLiteral("FATAL:  no pg_hba.conf entry for host \"10.1.2.3\", user "
                               "\"analyst\", database \"warehouse\", SSL encryption")),
        target());

    QCOMPARE(diagnosis.failure, ConnectFailure::HostNotAllowed);
    QVERIFY2(!diagnosis.nextAction.contains(QStringLiteral("SSL mode")),
             qPrintable(diagnosis.nextAction));
}

void TestConnectFailure::aRejectedPasswordAlsoWarnsAboutTheUserName() {
    // PostgreSQL reports an unknown role and a wrong password identically under
    // password authentication. Saying only "check the password" is how someone
    // spends ten minutes on a typo in the user name.
    const ConnectDiagnosis diagnosis = diagnoseConnectFailure(
        asLibpq(QStringLiteral("FATAL:  password authentication failed for user \"analyst\"")),
        target());

    QCOMPARE(diagnosis.failure, ConnectFailure::PasswordRejected);
    QVERIFY(diagnosis.summary.contains(QStringLiteral("analyst")));
    QVERIFY(diagnosis.nextAction.contains(QStringLiteral("user name")));
}

void TestConnectFailure::missingRoleAndMissingDatabaseAreDifferentAnswers() {
    const ConnectDiagnosis role = diagnoseConnectFailure(
        asLibpq(QStringLiteral("FATAL:  role \"analyst\" does not exist")), target());
    const ConnectDiagnosis database = diagnoseConnectFailure(
        asLibpq(QStringLiteral("FATAL:  database \"warehouse\" does not exist")), target());

    QCOMPARE(role.failure, ConnectFailure::RoleNotFound);
    QCOMPARE(database.failure, ConnectFailure::DatabaseNotFound);
    QVERIFY(role.summary.contains(QStringLiteral("analyst")));
    QVERIFY(database.summary.contains(QStringLiteral("warehouse")));
    QVERIFY(role.summary != database.summary);
    QVERIFY(role.nextAction != database.nextAction);
}

void TestConnectFailure::anUnrecognisedMessageIsKeptWordForWord() {
    // A guess would be worse than nothing, because the user acts on it. An
    // unrecognised message is still the only true account of what happened, so
    // it survives intact as the summary.
    const QString message = QStringLiteral("could not create socket: Too many open files");
    const ConnectDiagnosis diagnosis = diagnoseConnectFailure(message, target());

    QCOMPARE(diagnosis.failure, ConnectFailure::Unknown);
    QCOMPARE(diagnosis.summary, message);
    QVERIFY(diagnosis.nextAction.contains(QStringLiteral("10.1.2.3:5432")));
}

void TestConnectFailure::anEmptyTargetStillProducesEnglish() {
    // libpq reports no user or database for a failure early enough in the
    // handshake. A sentence written around a name and handed an empty string
    // is how `rejected the password for user ""` reaches a screen.
    const ConnectDiagnosis diagnosis = diagnoseConnectFailure(
        asLibpq(QStringLiteral("FATAL:  password authentication failed for user \"analyst\"")),
        ConnectTarget{});

    QVERIFY2(!diagnosis.summary.contains(QStringLiteral("\"\"")), qPrintable(diagnosis.summary));
    QVERIFY(diagnosis.summary.contains(QStringLiteral("the user")));
    QVERIFY(diagnosis.summary.contains(QStringLiteral("the server")));
}

void TestConnectFailure::aTlsSocketFailureIsNotACertificateProblem() {
    // "SSL SYSCALL error: EOF detected" is the socket going away mid-handshake.
    // Filing it with the certificate failures sends the user to check a CA
    // that was never involved.
    const ConnectDiagnosis diagnosis =
        diagnoseConnectFailure(QStringLiteral("SSL SYSCALL error: EOF detected"), target());

    QCOMPARE(diagnosis.failure, ConnectFailure::ConnectionClosedEarly);
    QVERIFY2(!diagnosis.nextAction.contains(QStringLiteral("certificate")),
             qPrintable(diagnosis.nextAction));
}

void TestConnectFailure::causeNamesAreStable() {
    // These reach log lines and bug reports; renaming one is a decision.
    QCOMPARE(QString::fromUtf8(toString(ConnectFailure::HostNotAllowed)),
             QStringLiteral("host-not-allowed"));
    QCOMPARE(QString::fromUtf8(toString(ConnectFailure::PasswordRejected)),
             QStringLiteral("password-rejected"));
    QCOMPARE(QString::fromUtf8(toString(ConnectFailure::Unknown)), QStringLiteral("unknown"));
}

QTEST_GUILESS_MAIN(TestConnectFailure)
#include "tst_connectfailure.moc"
