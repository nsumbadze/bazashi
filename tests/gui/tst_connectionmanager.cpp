// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QMessageBox>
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
using bazashi::app::SecretResult;
using bazashi::app::SecretStatus;
using bazashi::app::SessionPasswords;
using bazashi::app::WorkspaceStore;
using bazashi::db::PasswordPolicy;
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

/// A keyring that answers when told to, and never touches the real one.
class ScriptedSecrets final : public bazashi::app::SecretStore {
public:
    static ScriptedSecrets* install() {
        auto store = std::make_unique<ScriptedSecrets>();
        ScriptedSecrets* pointer = store.get();
        SecretStore::setSharedForTesting(std::move(store));
        return pointer;
    }
    [[nodiscard]] bool isAvailable() const override { return true; }
    [[nodiscard]] QString backendName() const override { return QStringLiteral("scripted"); }
    void store(const QString& id, const QString&, const QString&) override { storedIds << id; }
    void lookup(const QString& id) override { lookedUp << id; }
    void clear(const QString& id) override { clearedIds << id; }

    QStringList storedIds;
    QStringList lookedUp;
    QStringList clearedIds;
};

SecretResult failure(SecretStatus status) {
    return {.status = status, .value = {}, .message = QStringLiteral("<b>locked</b>")};
}

} // namespace

class TestConnectionManager : public QObject {
    Q_OBJECT

private slots:
    void announcesAConnectionBeforeItOpens();
    void aRestoredConnectionIsNotAnnouncedAsUserInitiated();
    void announcesRemovalWhileTheConnectionIsStillUsable();
    void forgettingAlsoDropsTheInMemoryPassword();
    void aPolicyThatKeepsNothingEmptiesTheKeyringEvenWithoutAPassword_data();
    void aPolicyThatKeepsNothingEmptiesTheKeyringEvenWithoutAPassword();
    void aKeyringFailureIsShown();
    void connectionsRestoredTogetherEachGetTheirOwnAnswer();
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

void TestConnectionManager::aPolicyThatKeepsNothingEmptiesTheKeyringEvenWithoutAPassword_data() {
    QTest::addColumn<PasswordPolicy>("policy");
    QTest::addColumn<bool>("cleared");
    QTest::newRow("until restart") << PasswordPolicy::UntilRestart << true;
    QTest::newRow("never") << PasswordPolicy::Never << true;
    QTest::newRow("forever") << PasswordPolicy::Forever << false;
}

void TestConnectionManager::aPolicyThatKeepsNothingEmptiesTheKeyringEvenWithoutAPassword() {
    // Editing a connection from "forever" to "never" leaves the field blank:
    // there is nothing to type. That is exactly when the old entry must go.
    QFETCH(const PasswordPolicy, policy);
    QFETCH(const bool, cleared);
    const ScriptedSecrets* secrets = ScriptedSecrets::install();
    bazashi::db::ConnectionConfig config = unreachableConfig();
    config.passwordPolicy = policy;

    ConnectionManager::remember(config, QString());
    QCOMPARE(secrets->clearedIds, cleared ? QStringList{config.id} : QStringList());
    QCOMPARE(secrets->storedIds, QStringList());
}

void TestConnectionManager::aKeyringFailureIsShown() {
    ScriptedSecrets* secrets = ScriptedSecrets::install();
    QWidget parent;
    WorkspaceStore workspace;
    ConnectionManager manager(workspace, parent);
    const Connection* connection = manager.add(unreachableConfig(), QStringLiteral("secret"));
    const QString id = connection->config().id;
    const auto boxes = [&parent] { return parent.findChildren<QMessageBox*>(); };

    emit secrets->stored(id, {.status = SecretStatus::Ok, .value = {}, .message = {}});
    emit secrets->cleared(id, {.status = SecretStatus::Ok, .value = {}, .message = {}});
    emit secrets->cleared(id, {.status = SecretStatus::NotFound, .value = {}, .message = {}});
    QVERIFY(boxes().isEmpty());

    for (const bool storing : {true, false}) {
        if (storing) {
            emit secrets->stored(id, failure(SecretStatus::Cancelled));
        } else {
            emit secrets->cleared(id, failure(SecretStatus::Error));
        }
        QCOMPARE(boxes().size(), 1);
        QMessageBox* box = boxes().constFirst();
        QVERIFY2(box->text().contains(QStringLiteral("nowhere")), qPrintable(box->text()));
        QVERIFY(box->text().contains(QStringLiteral("<b>locked</b>")));
        QCOMPARE(box->textFormat(), Qt::PlainText);
        delete box;
    }

    // No keyring at all says so quietly: it answers this for every connection.
    QSignalSpy message(&manager, &ConnectionManager::message);
    emit secrets->cleared(id, failure(SecretStatus::Unavailable));
    QVERIFY(boxes().isEmpty());
    QCOMPARE(message.count(), 1);
}

void TestConnectionManager::connectionsRestoredTogetherEachGetTheirOwnAnswer() {
    // Startup looks up every saved connection at once and the keyring answers
    // in its own order. A listener spent on the first answer it saw, whoever
    // that was for, left its own connection waiting forever.
    ScriptedSecrets* secrets = ScriptedSecrets::install();
    QWidget parent;
    WorkspaceStore workspace;
    ConnectionManager manager(workspace, parent);
    bazashi::db::ConnectionConfig config = unreachableConfig();
    config.passwordPolicy = PasswordPolicy::Forever;
    Connection* first = manager.addSaved(config);
    config.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    Connection* second = manager.addSaved(config);
    QCOMPARE(secrets->lookedUp, QStringList({first->config().id, second->config().id}));

    QSignalSpy firstTried(first, &Connection::openFailed);
    QSignalSpy secondTried(second, &Connection::openFailed);
    emit secrets->looked(second->config().id, failure(SecretStatus::NotFound));
    emit secrets->looked(first->config().id, failure(SecretStatus::NotFound));
    QVERIFY(bazashi::test::waitForCount(secondTried, 1));
    QVERIFY2(bazashi::test::waitForCount(firstTried, 1, 3000),
             "the other connection's answer used up this one's");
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
