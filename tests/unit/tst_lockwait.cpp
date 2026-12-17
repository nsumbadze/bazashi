// SPDX-License-Identifier: GPL-3.0-or-later

#include <QTest>

#include "core/LockWait.h"

using bazashi::core::LockBlocker;

namespace {

QLocale english() {
    return QLocale(QLocale::English, QLocale::UnitedStates);
}

} // namespace

class TestLockWait : public QObject {
    Q_OBJECT

private slots:
    void durations_data();
    void durations();
    void oneBlockerIsNamedWithWhatItIsDoing();
    void theFirstIsNamedAndTheRestCounted();
    void whatTheServerDidNotSayIsLeftOut();
    void aLongQueryIsCutToOneLine();
    void nothingToNameIsEmpty();
};

void TestLockWait::durations_data() {
    QTest::addColumn<qint64>("seconds");
    QTest::addColumn<QString>("expected");
    QTest::newRow("seconds") << qint64{12} << QStringLiteral("12 s");
    QTest::newRow("minutes") << qint64{185} << QStringLiteral("3 min");
    QTest::newRow("whole hours") << qint64{7200} << QStringLiteral("2 h");
    QTest::newRow("hours and minutes") << qint64{7500} << QStringLiteral("2 h 5 min");
}

void TestLockWait::durations() {
    QFETCH(qint64, seconds);
    QFETCH(QString, expected);
    QCOMPARE(bazashi::core::describeDuration(seconds, english()), expected);
}

void TestLockWait::oneBlockerIsNamedWithWhatItIsDoing() {
    const LockBlocker blocker{.pid = 4821,
                              .user = QStringLiteral("alice"),
                              .state = QStringLiteral("idle in transaction"),
                              .stateSeconds = 190,
                              .query = QStringLiteral("UPDATE accounts SET balance = 0")};
    QCOMPARE(bazashi::core::describeBlockers({blocker}, english()),
             QStringLiteral("Waiting on pid 4821 (alice, idle in transaction for 3 min): "
                            "UPDATE accounts SET balance = 0"));
}

void TestLockWait::theFirstIsNamedAndTheRestCounted() {
    const QList<LockBlocker> blockers{
        LockBlocker{
            .pid = 10, .user = QStringLiteral("a"), .state = {}, .stateSeconds = -1, .query = {}},
        LockBlocker{
            .pid = 11, .user = QStringLiteral("b"), .state = {}, .stateSeconds = -1, .query = {}},
        LockBlocker{
            .pid = 12, .user = QStringLiteral("c"), .state = {}, .stateSeconds = -1, .query = {}},
    };
    QCOMPARE(bazashi::core::describeBlockers(blockers, english()),
             QStringLiteral("Waiting on pid 10 (a) and 2 more"));
}

void TestLockWait::whatTheServerDidNotSayIsLeftOut() {
    // Another user's session, seen without the privilege to read its query.
    const LockBlocker hidden{.pid = 7, .user = {}, .state = {}, .stateSeconds = -1, .query = {}};
    QCOMPARE(bazashi::core::describeBlockers({hidden}, english()),
             QStringLiteral("Waiting on pid 7"));
    const LockBlocker noDuration{
        .pid = 7, .user = {}, .state = QStringLiteral("active"), .stateSeconds = -1, .query = {}};
    QCOMPARE(bazashi::core::describeBlockers({noDuration}, english()),
             QStringLiteral("Waiting on pid 7 (active)"));
}

void TestLockWait::aLongQueryIsCutToOneLine() {
    const LockBlocker blocker{.pid = 1,
                              .user = {},
                              .state = {},
                              .stateSeconds = -1,
                              .query =
                                  QStringLiteral("SELECT\n  ") + QString(500, QLatin1Char('x'))};
    const QString text = bazashi::core::describeBlockers({blocker}, english());
    QVERIFY(!text.contains(QLatin1Char('\n')));
    QVERIFY(text.endsWith(QChar(0x2026)));
    QVERIFY2(text.size() < 160, qPrintable(text));
}

void TestLockWait::nothingToNameIsEmpty() {
    QVERIFY(bazashi::core::describeBlockers({}, english()).isEmpty());
}

QTEST_GUILESS_MAIN(TestLockWait)
#include "tst_lockwait.moc"
