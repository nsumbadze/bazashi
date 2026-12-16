// SPDX-License-Identifier: GPL-3.0-or-later

#include <QTest>

#include "core/ScriptLog.h"

using bazashi::core::ScriptLog;
using bazashi::core::ScriptLogEntry;

class TestScriptLog : public QObject {
    Q_OBJECT

private slots:
    void repeatsCollapseIntoOneEntry();
    void aDifferentVerbStartsANewEntry();
    void statementsWithoutACountDoNotClaimZeroRows();
    void mergingCollapsesAcrossTheSeam();
    void mergingDeltasEqualsAppendingDirectly();
    void takeHandsOverAndEmpties();
    void theLogIsBoundedAndCountsWhatItDropped();
    void verbFromTag_data();
    void verbFromTag();
    void describe_data();
    void describe();
};

void TestScriptLog::repeatsCollapseIntoOneEntry() {
    ScriptLog log;
    log.append(QStringLiteral("INSERT"), 20, 3);
    log.append(QStringLiteral("INSERT"), 22, 4);
    log.append(QStringLiteral("INSERT"), 1, 9);
    QCOMPARE(log.entries().size(), 1U);
    const ScriptLogEntry& entry = log.entries().front();
    QCOMPARE(entry.statements, 3);
    QCOMPARE(entry.rows, 43);
    QCOMPARE(entry.firstLine, 3);
    QCOMPARE(entry.lastLine, 9);
}

void TestScriptLog::aDifferentVerbStartsANewEntry() {
    ScriptLog log;
    log.append(QStringLiteral("INSERT"), 1, 1);
    log.append(QStringLiteral("UPDATE"), 5, 2);
    log.append(QStringLiteral("INSERT"), 1, 3);
    QCOMPARE(log.entries().size(), 3U);
    QCOMPARE(log.entries().at(1).verb, QStringLiteral("UPDATE"));
}

void TestScriptLog::statementsWithoutACountDoNotClaimZeroRows() {
    ScriptLog log;
    log.append(QStringLiteral("CREATE TABLE"), -1, 1);
    log.append(QStringLiteral("CREATE TABLE"), -1, 2);
    QCOMPARE(log.entries().front().rows, -1);

    // Once any statement in a run reports a count, the run has one.
    log.append(QStringLiteral("CREATE TABLE"), 0, 3);
    QCOMPARE(log.entries().front().rows, 0);
}

void TestScriptLog::mergingCollapsesAcrossTheSeam() {
    ScriptLog shown;
    shown.append(QStringLiteral("INSERT"), 10, 1);

    ScriptLog delta;
    delta.append(QStringLiteral("INSERT"), 5, 2);
    delta.append(QStringLiteral("DELETE"), 2, 3);

    shown.merge(delta);
    QCOMPARE(shown.entries().size(), 2U);
    QCOMPARE(shown.entries().front().statements, 2);
    QCOMPARE(shown.entries().front().rows, 15);
    QCOMPARE(shown.entries().front().lastLine, 2);
}

void TestScriptLog::mergingDeltasEqualsAppendingDirectly() {
    // The GUI sees the run as a series of deltas cut wherever the I/O thread's
    // timer happened to fire. Where the cuts fall must not change the log.
    const QStringList verbs = {QStringLiteral("INSERT"),
                               QStringLiteral("INSERT"),
                               QStringLiteral("UPDATE"),
                               QStringLiteral("INSERT"),
                               QStringLiteral("INSERT"),
                               QStringLiteral("INSERT")};
    ScriptLog direct;
    for (int i = 0; i < verbs.size(); ++i) {
        direct.append(verbs.at(i), i, i + 1);
    }
    for (int cutEvery = 1; cutEvery <= verbs.size(); ++cutEvery) {
        ScriptLog producer;
        ScriptLog shown;
        for (int i = 0; i < verbs.size(); ++i) {
            producer.append(verbs.at(i), i, i + 1);
            if ((i + 1) % cutEvery == 0) {
                shown.merge(producer.take());
            }
        }
        shown.merge(producer.take());
        QCOMPARE(shown.entries().size(), direct.entries().size());
        for (std::size_t e = 0; e < direct.entries().size(); ++e) {
            QCOMPARE(shown.entries().at(e).statements, direct.entries().at(e).statements);
            QCOMPARE(shown.entries().at(e).rows, direct.entries().at(e).rows);
            QCOMPARE(shown.entries().at(e).lastLine, direct.entries().at(e).lastLine);
        }
    }
}

void TestScriptLog::takeHandsOverAndEmpties() {
    ScriptLog log;
    log.append(QStringLiteral("INSERT"), 1, 1);
    const ScriptLog taken = log.take();
    QCOMPARE(taken.entries().size(), 1U);
    QVERIFY(log.isEmpty());
}

void TestScriptLog::theLogIsBoundedAndCountsWhatItDropped() {
    // Alternating verbs defeat collapsing; the log must not grow with the file.
    ScriptLog log;
    const qint64 total = static_cast<qint64>(ScriptLog::kMaxEntries) + 500;
    for (qint64 i = 0; i < total; ++i) {
        log.append(i % 2 == 0 ? QStringLiteral("INSERT") : QStringLiteral("UPDATE"), 1, i + 1);
    }
    QCOMPARE(log.entries().size(), ScriptLog::kMaxEntries);
    QCOMPARE(log.droppedEntries(), 500);
    QCOMPARE(log.entries().back().lastLine, total);
}

void TestScriptLog::verbFromTag_data() {
    QTest::addColumn<QByteArray>("tag");
    QTest::addColumn<QString>("verb");
    QTest::newRow("insert") << QByteArray("INSERT 0 5") << QStringLiteral("INSERT");
    QTest::newRow("update") << QByteArray("UPDATE 12") << QStringLiteral("UPDATE");
    QTest::newRow("select") << QByteArray("SELECT 1") << QStringLiteral("SELECT");
    QTest::newRow("ddl") << QByteArray("CREATE TABLE") << QStringLiteral("CREATE TABLE");
    QTest::newRow("ddl, two words") << QByteArray("ALTER TABLE") << QStringLiteral("ALTER TABLE");
    QTest::newRow("no count") << QByteArray("SET") << QStringLiteral("SET");
    QTest::newRow("empty") << QByteArray() << QString();
}

void TestScriptLog::verbFromTag() {
    QFETCH(QByteArray, tag);
    QFETCH(QString, verb);
    QCOMPARE(ScriptLog::verbFromTag(tag), verb);
}

void TestScriptLog::describe_data() {
    QTest::addColumn<qint64>("statements");
    QTest::addColumn<qint64>("rows");
    QTest::addColumn<QString>("text");
    QTest::newRow("collapsed") << qint64{4210} << qint64{84944}
                               << QStringLiteral("INSERT ×4,210 · 84,944 rows");
    QTest::newRow("one row") << qint64{1} << qint64{1} << QStringLiteral("INSERT · 1 row");
    QTest::newRow("no count") << qint64{3} << qint64{-1} << QStringLiteral("INSERT ×3");
}

void TestScriptLog::describe() {
    QFETCH(qint64, statements);
    QFETCH(qint64, rows);
    QFETCH(QString, text);
    const ScriptLogEntry entry{.verb = QStringLiteral("INSERT"),
                               .statements = statements,
                               .rows = rows,
                               .firstLine = 1,
                               .lastLine = 1};
    QCOMPARE(ScriptLog::describe(entry, QLocale(QLocale::English, QLocale::UnitedStates)), text);
}

QTEST_GUILESS_MAIN(TestScriptLog)
#include "tst_scriptlog.moc"
