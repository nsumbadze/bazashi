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

class TestPgSession : public QObject {
    Q_OBJECT

private slots:
    void init();
    void aServerAskingForThePasswordInTheClearDoesNotGetIt();
    void anUnencryptedConnectionIsReportedAsOne();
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

QTEST_GUILESS_MAIN(TestPgSession)
#include "tst_pgsession.moc"
