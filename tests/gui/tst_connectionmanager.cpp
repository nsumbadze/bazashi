// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QSignalSpy>
#include <QTest>
#include <QUuid>
#include <QWidget>

#include "app/Connection.h"
#include "app/SecretStore.h"
#include "app/WorkspaceStore.h"
#include "db/api/ConnectionConfig.h"
#include "support/TestSupport.h"
#include "ui/ConnectionManager.h"

using bazashi::app::Connection;
using bazashi::app::SessionPasswords;
using bazashi::app::WorkspaceStore;
using bazashi::ui::ConnectionManager;

namespace {

/// A connection to nothing. The manager's job is the lifecycle -- announce,
/// hold, forget -- and none of it needs a server to reach. Port 1 is closed on
/// every machine, so the attempt fails quickly instead of hanging.
bazashi::db::ConnectionConfig unreachableConfig() {
    bazashi::db::ConnectionConfig config;
    config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    config.name = QStringLiteral("nowhere");
    config.host = QStringLiteral("127.0.0.1");
    config.port = 1;
    config.database = QStringLiteral("nothing");
    config.user = QStringLiteral("nobody");
    // Memory only: the keyring is never consulted, so this test needs no
    // Secret Service and can never prompt.
    config.passwordPolicy = bazashi::db::PasswordPolicy::UntilRestart;
    return config;
}

} // namespace

class TestConnectionManager : public QObject {
    Q_OBJECT

private slots:
    void announcesAConnectionBeforeItOpens();
    void aRestoredConnectionIsNotAnnouncedAsUserInitiated();
    void announcesRemovalWhileTheConnectionIsStillUsable();
    void forgettingAlsoDropsTheInMemoryPassword();
};

void TestConnectionManager::announcesAConnectionBeforeItOpens() {
    QWidget parent;
    WorkspaceStore workspace;
    ConnectionManager manager(workspace, parent);

    QSignalSpy added(&manager, &ConnectionManager::added);

    // The listener must be able to see the connection in the list already:
    // the window wires the schema tree from this signal, and a tree built
    // from a list that does not yet contain the connection shows nothing.
    std::size_t sizeWhenAnnounced = 0;
    QObject::connect(&manager, &ConnectionManager::added, &manager, [&](Connection*, bool) {
        sizeWhenAnnounced = manager.all().size();
    });

    Connection* connection = manager.add(unreachableConfig(), QStringLiteral("secret"));

    QVERIFY(connection != nullptr);
    QCOMPARE(added.count(), 1);
    QCOMPARE(added.at(0).at(1).toBool(), true);
    QCOMPARE(sizeWhenAnnounced, std::size_t{1});
    QCOMPARE(manager.all().size(), std::size_t{1});
}

void TestConnectionManager::aRestoredConnectionIsNotAnnouncedAsUserInitiated() {
    QWidget parent;
    WorkspaceStore workspace;
    ConnectionManager manager(workspace, parent);

    const bazashi::db::ConnectionConfig config = unreachableConfig();
    // Without this the manager would have nothing to open with and would put a
    // password prompt on screen, which is right for a person and wrong for a
    // restore -- and would hang this test, which is the useful proof.
    SessionPasswords::shared().remember(config.id, QStringLiteral("secret"));

    QSignalSpy added(&manager, &ConnectionManager::added);
    QVERIFY(manager.addSaved(config) != nullptr);

    QCOMPARE(added.count(), 1);
    QVERIFY2(!added.at(0).at(1).toBool(),
             "a connection restored at startup must not report itself as user initiated, or its "
             "failure arrives as a modal box in front of an interface nobody has looked at yet");

    SessionPasswords::shared().forget(config.id);
}

void TestConnectionManager::announcesRemovalWhileTheConnectionIsStillUsable() {
    QWidget parent;
    WorkspaceStore workspace;
    ConnectionManager manager(workspace, parent);

    Connection* connection = manager.add(unreachableConfig(), QStringLiteral("secret"));
    QSignalSpy removing(&manager, &ConnectionManager::removing);

    // Tabs and tree rows are dropped from this signal, and dropping them means
    // asking the connection what it is. If it were already destroyed -- or
    // already gone from the list -- every listener would be reading freed
    // memory to find out what to remove.
    QString nameWhenAnnounced;
    bool stillListed = false;
    QObject::connect(&manager, &ConnectionManager::removing, &manager, [&](Connection* going) {
        nameWhenAnnounced = going->config().name;
        stillListed =
            std::find(manager.all().begin(), manager.all().end(), going) != manager.all().end();
    });

    manager.forget(connection);

    QCOMPARE(removing.count(), 1);
    QCOMPARE(nameWhenAnnounced, QStringLiteral("nowhere"));
    QVERIFY2(stillListed, "listeners must still be able to find the connection they are dropping");
    QVERIFY(manager.all().empty());
}

void TestConnectionManager::forgettingAlsoDropsTheInMemoryPassword() {
    QWidget parent;
    WorkspaceStore workspace;
    ConnectionManager manager(workspace, parent);

    const bazashi::db::ConnectionConfig config = unreachableConfig();
    SessionPasswords::shared().remember(config.id, QStringLiteral("secret"));
    QVERIFY(!ConnectionManager::rememberedPassword(config).isEmpty());

    manager.forget(manager.add(config, QStringLiteral("secret")));

    // Removing a connection deletes its keyring entry. Leaving the copy held
    // in memory behind would keep the password alive for the rest of the run,
    // which is the same mistake in a shorter-lived place.
    QVERIFY2(ConnectionManager::rememberedPassword(config).isEmpty(),
             "the in-memory password outlived the connection it belonged to");
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    // Without this QSignalSpy records the connection argument as an empty
    // QVariant and says so on every emission.
    qRegisterMetaType<Connection*>("app::Connection*");
    TestConnectionManager testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_connectionmanager.moc"
