// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reaching a database through an SSH tunnel.
//
// Almost every test here is about what the command line does *not* contain,
// and about the two options that are never negotiable. A tunnel is a security
// mechanism; one that quietly accepts an unknown host key, or that puts a
// secret where `ps` can read it, is worse than no tunnel at all because the
// user believes they are protected.

#include <QTcpServer>
#include <QTest>

#include "app/SshTunnel.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

db::ConnectionConfig tunnelled() {
    db::ConnectionConfig config;
    // What the database calls itself, on the far side of the jump host.
    config.host = QStringLiteral("db.internal");
    config.port = 5432;
    config.database = QStringLiteral("orders");
    config.user = QStringLiteral("reader");

    config.sshEnabled = true;
    config.sshHost = QStringLiteral("jump.example");
    config.sshPort = 2222;
    config.sshUser = QStringLiteral("deploy");
    return config;
}

} // namespace

class TestSshTunnel : public QObject {
    Q_OBJECT

private slots:
    void theForwardBindsLoopbackOnlyAndTargetsTheDatabase();
    void theDestinationCannotBeReadAsAnOption();
    void hostKeyCheckingIsNeverDisabled();
    void sshIsNeverAllowedToPrompt();
    void noSecretIsEverOnTheCommandLine();
    void anExplicitKeyIsUsedOnItsOwn();
    void theAgentIsTheDefault();
    void aChosenPortIsFreeAndOnLoopback();
    void theConnectionIsRewrittenToTheLocalEnd();
};

void TestSshTunnel::theForwardBindsLoopbackOnlyAndTargetsTheDatabase() {
    const QStringList arguments = app::SshTunnel::argumentsFor(tunnelled(), 55555);

    const int index = static_cast<int>(arguments.indexOf(QStringLiteral("-L")));
    QVERIFY2(index >= 0, qPrintable(arguments.join(u' ')));
    // 127.0.0.1 first: bound to every interface, the forward would put the
    // database on the network for anyone who can reach this machine.
    QCOMPARE(arguments.at(index + 1), QStringLiteral("127.0.0.1:55555:db.internal:5432"));

    QVERIFY(arguments.contains(QStringLiteral("deploy@jump.example")));
    QVERIFY(arguments.contains(QStringLiteral("2222")));
    // No remote command and no shell: the process exists to hold a forward.
    QVERIFY(arguments.contains(QStringLiteral("-N")));
    QVERIFY(arguments.contains(QStringLiteral("-T")));
}

void TestSshTunnel::theDestinationCannotBeReadAsAnOption() {
    const QStringList arguments = app::SshTunnel::argumentsFor(tunnelled(), 1234);
    QCOMPARE(arguments.last(), QStringLiteral("deploy@jump.example"));
    QCOMPARE(arguments.at(arguments.size() - 2), QStringLiteral("--"));

    db::ConnectionConfig host = tunnelled();
    host.sshHost = QStringLiteral("-oProxyCommand=true");
    host.sshUser.clear();
    db::ConnectionConfig user = tunnelled();
    user.sshUser = QStringLiteral("-oProxyCommand=true");
    for (const db::ConnectionConfig& config : {host, user}) {
        QVERIFY(!config.isValid());
        // Refused before ssh is started, not by the session afterwards.
        app::SshTunnel tunnel;
        QVERIFY(!tunnel.open(config, 500));
        QCOMPARE(tunnel.error(), config.validationError());

        // Left alone when the tunnel is off: the fields are not used.
        db::ConnectionConfig off = config;
        off.sshEnabled = false;
        QVERIFY(off.isValid());
    }
}

void TestSshTunnel::hostKeyCheckingIsNeverDisabled() {
    const QStringList arguments = app::SshTunnel::argumentsFor(tunnelled(), 1234);
    const QString joined = arguments.join(QLatin1Char(' '));

    QVERIFY2(arguments.contains(QStringLiteral("StrictHostKeyChecking=yes")), qPrintable(joined));
    // The three ways this gets weakened "temporarily" and then shipped.
    QVERIFY2(!joined.contains(QStringLiteral("StrictHostKeyChecking=no")), qPrintable(joined));
    QVERIFY2(!joined.contains(QStringLiteral("accept-new")), qPrintable(joined));
    QVERIFY2(!joined.contains(QStringLiteral("UserKnownHostsFile=/dev/null")), qPrintable(joined));

    // And a forward that cannot be established must fail rather than leave a
    // connected session with nothing listening on the local end.
    QVERIFY(arguments.contains(QStringLiteral("ExitOnForwardFailure=yes")));
}

void TestSshTunnel::sshIsNeverAllowedToPrompt() {
    // There is no terminal behind a GUI, so a prompt is a hang with no
    // explanation. Failing is something the user can read and act on.
    QVERIFY(
        app::SshTunnel::argumentsFor(tunnelled(), 1234).contains(QStringLiteral("BatchMode=yes")));
}

void TestSshTunnel::noSecretIsEverOnTheCommandLine() {
    // argv is world-readable through ps. Authentication here is the agent or a
    // key file, and there is deliberately no password field to leak.
    db::ConnectionConfig config = tunnelled();
    config.sshKeyFile = QStringLiteral("/home/someone/.ssh/id_ed25519");

    const QString joined = app::SshTunnel::argumentsFor(config, 1234).join(QLatin1Char(' '));
    for (const QString& forbidden : {QStringLiteral("password"),
                                     QStringLiteral("Password"),
                                     QStringLiteral("sshpass"),
                                     QStringLiteral("PasswordAuthentication=yes")}) {
        QVERIFY2(!joined.contains(forbidden), qPrintable(joined));
    }
}

void TestSshTunnel::anExplicitKeyIsUsedOnItsOwn() {
    db::ConnectionConfig config = tunnelled();
    config.sshKeyFile = QStringLiteral("/home/someone/.ssh/id_ed25519");

    const QStringList arguments = app::SshTunnel::argumentsFor(config, 1234);
    const int index = static_cast<int>(arguments.indexOf(QStringLiteral("-i")));
    QVERIFY(index >= 0);
    QCOMPARE(arguments.at(index + 1), config.sshKeyFile);

    // Without IdentitiesOnly, ssh offers the agent and every default identity
    // first, which on a server that counts failures is how an account is
    // locked out by opening a connection.
    QVERIFY(arguments.contains(QStringLiteral("IdentitiesOnly=yes")));
}

void TestSshTunnel::theAgentIsTheDefault() {
    // No key file: the agent. Its key is unlocked once, never read by this
    // process, and there is no passphrase for anything here to hold.
    const QStringList arguments = app::SshTunnel::argumentsFor(tunnelled(), 1234);
    QVERIFY(!arguments.contains(QStringLiteral("-i")));
    QVERIFY(!arguments.contains(QStringLiteral("IdentitiesOnly=yes")));
}

void TestSshTunnel::aChosenPortIsFreeAndOnLoopback() {
    const quint16 port = app::SshTunnel::chooseLocalPort();
    QVERIFY2(port != 0, "no loopback port could be chosen");

    // Free at the moment it was chosen, which is what the caller is promised.
    QTcpServer server;
    QVERIFY2(server.listen(QHostAddress::LocalHost, port),
             qPrintable(QStringLiteral("port %1 was not actually free").arg(port)));
}

void TestSshTunnel::theConnectionIsRewrittenToTheLocalEnd() {
    const db::ConnectionConfig config = tunnelled();
    const db::ConnectionConfig local = app::SshTunnel::throughTunnel(config, 55555);

    QCOMPARE(local.host, QStringLiteral("127.0.0.1"));
    QCOMPARE(local.port, 55555);
    // Everything else is untouched -- and the original still says where the
    // database really is, so turning the tunnel off needs no editing back.
    QCOMPARE(local.database, config.database);
    QCOMPARE(local.user, config.user);
    QCOMPARE(config.host, QStringLiteral("db.internal"));
}

QTEST_GUILESS_MAIN(TestSshTunnel)
#include "tst_sshtunnel.moc"
