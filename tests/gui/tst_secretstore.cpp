// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keyring is shared with everything else on the machine, so every test here
// uses a connection id unique to this process and removes what it stored. A
// test that left entries behind, or that touched an entry it did not create,
// would be interfering with the developer's actual passwords.

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <QUuid>

#include "app/LibsecretStore.h"
#include "app/SecretStore.h"
#include "support/TestSupport.h"

using namespace bazashi;
using bazashi::app::SecretResult;
using bazashi::app::SecretStatus;

class TestSecretStore : public QObject {
    Q_OBJECT

private slots:
    void fallbackStoresNothingAndSaysSo();
    void fallbackClearSucceedsBecauseNothingWasStored();

    void roundTripsThroughTheKeyring();
    void lookupOfAnUnknownConnectionIsNotAnError();
    void storingTwiceReplacesRatherThanDuplicating();
    void clearRemovesTheEntry();
    void destroyingTheStoreMidOperationDoesNotCrash();

private:
    [[nodiscard]] static QString uniqueConnectionId();
    [[nodiscard]] static bool keyringAvailable();
};

QString TestSecretStore::uniqueConnectionId() {
    return QStringLiteral("bazashi-test-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

bool TestSecretStore::keyringAvailable() {
#if BAZASHI_WITH_LIBSECRET
    return app::SecretStore::shared().isAvailable();
#else
    return false;
#endif
}

void TestSecretStore::fallbackStoresNothingAndSaysSo() {
    // Falling back to a file because the keyring is missing would turn
    // "credentials never touch disk" into a lie. The fallback stores nothing
    // and reports that plainly.
    app::NoSecretStore store;
    QVERIFY(!store.isAvailable());

    QSignalSpy stored(&store, &app::SecretStore::stored);
    store.store(QStringLiteral("id"), QStringLiteral("label"), test::uniqueTestPassword());
    QVERIFY(test::waitForCount(stored, 1, 2000));

    const auto result = stored.at(0).at(1).value<SecretResult>();
    QCOMPARE(result.status, SecretStatus::Unavailable);
    QVERIFY2(!result.message.isEmpty(), "the user has to be told the password was not saved");
    QVERIFY(result.message.contains(QStringLiteral("each session")));
}

void TestSecretStore::fallbackClearSucceedsBecauseNothingWasStored() {
    // "Forget this password" achieved what it promised, so reporting failure
    // would make a working action look broken.
    app::NoSecretStore store;
    QSignalSpy cleared(&store, &app::SecretStore::cleared);
    store.clear(QStringLiteral("id"));
    QVERIFY(test::waitForCount(cleared, 1, 2000));
    QCOMPARE(cleared.at(0).at(1).value<SecretResult>().status, SecretStatus::Ok);
}

void TestSecretStore::roundTripsThroughTheKeyring() {
    if (!keyringAvailable()) {
        QSKIP("no Secret Service on this machine");
    }

    const QString connectionId = uniqueConnectionId();
    // Generated at runtime: a literal would also appear in this source file and
    // make any leak scan report a false positive.
    const QString password = test::uniqueTestPassword();

    app::SecretStore& store = app::SecretStore::shared();

    QSignalSpy stored(&store, &app::SecretStore::stored);
    store.store(connectionId, QStringLiteral("bazashi test entry"), password);
    QVERIFY2(test::waitForCount(stored, 1, 20000), "the keyring did not answer");
    const auto storeResult = stored.at(0).at(1).value<SecretResult>();
    if (storeResult.status != SecretStatus::Ok) {
        QSKIP(qPrintable(QStringLiteral("keyring refused: %1").arg(storeResult.message)));
    }

    QSignalSpy looked(&store, &app::SecretStore::looked);
    store.lookup(connectionId);
    QVERIFY(test::waitForCount(looked, 1, 20000));

    const auto lookupResult = looked.at(0).at(1).value<SecretResult>();
    QCOMPARE(lookupResult.status, SecretStatus::Ok);
    QCOMPARE(lookupResult.value, password);
    QCOMPARE(looked.at(0).at(0).toString(), connectionId);

    QSignalSpy cleared(&store, &app::SecretStore::cleared);
    store.clear(connectionId);
    QVERIFY(test::waitForCount(cleared, 1, 20000));
    QCOMPARE(cleared.at(0).at(1).value<SecretResult>().status, SecretStatus::Ok);
}

void TestSecretStore::lookupOfAnUnknownConnectionIsNotAnError() {
    if (!keyringAvailable()) {
        QSKIP("no Secret Service on this machine");
    }

    // A user who has not saved a password is in a normal state, not a broken
    // one, and the difference decides whether the UI shows an error.
    app::SecretStore& store = app::SecretStore::shared();
    QSignalSpy looked(&store, &app::SecretStore::looked);
    store.lookup(uniqueConnectionId());
    QVERIFY(test::waitForCount(looked, 1, 20000));

    const auto result = looked.at(0).at(1).value<SecretResult>();
    if (result.status != SecretStatus::NotFound && result.status != SecretStatus::Ok) {
        // Anything else means no service answered -- Unavailable on a runner
        // with no session bus, Error when the bus exists but nothing is behind
        // it. Either way the environment cannot tell "no such password" from
        // "no keyring", which is the distinction this test exists to check, so
        // it skips rather than asserting one against the other.
        QSKIP(qPrintable(QStringLiteral("no Secret Service answered (status %1): %2")
                             .arg(static_cast<int>(result.status))
                             .arg(result.message)));
    }
    QCOMPARE(result.status, SecretStatus::NotFound);
    QVERIFY(result.value.isEmpty());
}

void TestSecretStore::storingTwiceReplacesRatherThanDuplicating() {
    if (!keyringAvailable()) {
        QSKIP("no Secret Service on this machine");
    }

    const QString connectionId = uniqueConnectionId();
    const QString first = test::uniqueTestPassword();
    const QString second = test::uniqueTestPassword();
    QVERIFY(first != second);

    app::SecretStore& store = app::SecretStore::shared();
    QSignalSpy stored(&store, &app::SecretStore::stored);

    store.store(connectionId, QStringLiteral("bazashi test entry"), first);
    QVERIFY(test::waitForCount(stored, 1, 20000));
    if (stored.at(0).at(1).value<SecretResult>().status != SecretStatus::Ok) {
        QSKIP("keyring refused the first store");
    }

    store.store(connectionId, QStringLiteral("bazashi test entry"), second);
    QVERIFY(test::waitForCount(stored, 2, 20000));

    QSignalSpy looked(&store, &app::SecretStore::looked);
    store.lookup(connectionId);
    QVERIFY(test::waitForCount(looked, 1, 20000));

    // Changing a password must replace the entry. Two entries under one
    // attribute set would make which one is returned a coin toss.
    QCOMPARE(looked.at(0).at(1).value<SecretResult>().value, second);

    QSignalSpy cleared(&store, &app::SecretStore::cleared);
    store.clear(connectionId);
    QVERIFY(test::waitForCount(cleared, 1, 20000));
}

void TestSecretStore::clearRemovesTheEntry() {
    if (!keyringAvailable()) {
        QSKIP("no Secret Service on this machine");
    }

    const QString connectionId = uniqueConnectionId();
    app::SecretStore& store = app::SecretStore::shared();

    QSignalSpy stored(&store, &app::SecretStore::stored);
    store.store(connectionId, QStringLiteral("bazashi test entry"), test::uniqueTestPassword());
    QVERIFY(test::waitForCount(stored, 1, 20000));
    if (stored.at(0).at(1).value<SecretResult>().status != SecretStatus::Ok) {
        QSKIP("keyring refused the store");
    }

    QSignalSpy cleared(&store, &app::SecretStore::cleared);
    store.clear(connectionId);
    QVERIFY(test::waitForCount(cleared, 1, 20000));
    QCOMPARE(cleared.at(0).at(1).value<SecretResult>().status, SecretStatus::Ok);

    QSignalSpy looked(&store, &app::SecretStore::looked);
    store.lookup(connectionId);
    QVERIFY(test::waitForCount(looked, 1, 20000));
    QCOMPARE(looked.at(0).at(1).value<SecretResult>().status, SecretStatus::NotFound);
}

void TestSecretStore::destroyingTheStoreMidOperationDoesNotCrash() {
    if (!keyringAvailable()) {
        QSKIP("no Secret Service on this machine");
    }

    // The shutdown path: an operation is in flight, the store goes away, and
    // the keyring answers afterwards. This is exactly what the asynchronous API
    // was chosen for -- a synchronous call could not be abandoned at all.
    const QString connectionId = uniqueConnectionId();
    {
        auto store = std::make_unique<app::LibsecretStore>();
        store->lookup(connectionId);
        // No wait: the destructor runs while the request is outstanding.
    }

    // Let any late callback arrive. If the operation wrote through a dangling
    // owner, this is where it would show -- and ASan would say so.
    QTest::qWait(500);
    QVERIFY(true);
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    // QCoreApplication is enough: no widgets are involved, only the glib main
    // loop that libsecret dispatches its callbacks on.
    QCoreApplication app(argc, argv);
    TestSecretStore testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_secretstore.moc"
