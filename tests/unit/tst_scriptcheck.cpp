// SPDX-License-Identifier: GPL-3.0-or-later

#include <QBuffer>
#include <QTest>

#include <atomic>

#include "core/sql/ScriptCheck.h"

using namespace bazashi::core::sql;

namespace {

ScriptCheck checkBytes(const QByteArray& bytes, ScriptCheckOptions options = {}) {
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    return checkScript(buffer, options);
}

} // namespace

class TestScriptCheck : public QObject {
    Q_OBJECT

private slots:
    void countsStatementsAndBytes();
    void chunkSizeDoesNotChangeTheAnswer();
    void aRefusalIsReportedWithItsLine();
    void aRefusalAtTheEndOfTheFileIsFound();
    void kindsAreCountedOnlyWhenAsked();
    void unqualifiedWritesAreCountedSeparately();
    void progressIsReportedPerChunk();
    void cancellingStopsBetweenChunks();
    void anUnreadableDeviceIsAReadError();
    void everyRefusalReadsAsASentenceWithItsLine();
};

void TestScriptCheck::countsStatementsAndBytes() {
    const QByteArray sql = "CREATE TABLE t (x int);\nINSERT INTO t VALUES (1);\nSELECT 1";
    const ScriptCheck check = checkBytes(sql);
    QVERIFY(check.ok());
    QCOMPARE(check.statements, 3);
    QCOMPARE(check.bytes, sql.size());
}

void TestScriptCheck::chunkSizeDoesNotChangeTheAnswer() {
    QByteArray sql;
    for (int i = 0; i < 200; ++i) {
        sql += "INSERT INTO t VALUES (" + QByteArray::number(i) + ", 'a;b', $$x;y$$);\n";
    }
    for (const qsizetype chunk :
         {qsizetype{1}, qsizetype{7}, qsizetype{4096}, qsizetype{1} << 20}) {
        const ScriptCheck check =
            checkBytes(sql, {.countKinds = false, .chunkBytes = chunk, .limits = {}});
        QVERIFY(check.ok());
        QCOMPARE(check.statements, 200);
    }
}

void TestScriptCheck::aRefusalIsReportedWithItsLine() {
    const ScriptCheck check = checkBytes("SELECT 1;\nSELECT 2;\nCOMMIT;\nSELECT 3;");
    QVERIFY(!check.ok());
    QVERIFY(check.refusal.has_value());
    QCOMPARE(check.refusal->reason, ScriptRefusal::Reason::TransactionControl);
    QCOMPARE(check.refusal->line, 3);
}

void TestScriptCheck::aRefusalAtTheEndOfTheFileIsFound() {
    // Found only by finish(): the quote is still open when the bytes run out.
    const ScriptCheck check = checkBytes("SELECT 1;\nSELECT 'never closed");
    QVERIFY(check.refusal.has_value());
    QCOMPARE(check.refusal->reason, ScriptRefusal::Reason::Unterminated);
    QCOMPARE(check.refusal->line, 2);
}

void TestScriptCheck::kindsAreCountedOnlyWhenAsked() {
    const QByteArray sql = "SELECT 1;\nINSERT INTO t VALUES (1);\nINSERT INTO t VALUES (2);\n"
                           "DROP TABLE u;\nCREATE TABLE v (x int);";
    const ScriptCheck plain = checkBytes(sql);
    QCOMPARE(plain.count(StatementKind::Write), 0);

    const ScriptCheck counted =
        checkBytes(sql, {.countKinds = true, .chunkBytes = 1 << 20, .limits = {}});
    QCOMPARE(counted.count(StatementKind::Read), 1);
    QCOMPARE(counted.count(StatementKind::Write), 2);
    QCOMPARE(counted.count(StatementKind::Destructive), 1);
    QCOMPARE(counted.count(StatementKind::Structure), 1);
}

void TestScriptCheck::unqualifiedWritesAreCountedSeparately() {
    const ScriptCheck check =
        checkBytes("DELETE FROM t;\nDELETE FROM t WHERE x = 1;\nUPDATE t SET x = 2;",
                   {.countKinds = true, .chunkBytes = 1 << 20, .limits = {}});
    QCOMPARE(check.count(StatementKind::Write), 3);
    QCOMPARE(check.unqualifiedWrites, 2);
}

void TestScriptCheck::progressIsReportedPerChunk() {
    const QByteArray sql(1000, ' ');
    QBuffer buffer;
    buffer.setData(sql + "SELECT 1;");
    buffer.open(QIODevice::ReadOnly);
    QList<qint64> reports;
    const ScriptCheck check = checkScript(buffer,
                                          {.countKinds = false, .chunkBytes = 300, .limits = {}},
                                          [&reports](qint64 bytes) { reports.append(bytes); });
    QVERIFY(check.ok());
    QCOMPARE(reports.size(), 4);
    QCOMPARE(reports.back(), 1009);
}

void TestScriptCheck::cancellingStopsBetweenChunks() {
    QBuffer buffer;
    buffer.setData(QByteArray(10000, ' ') + "SELECT 1;");
    buffer.open(QIODevice::ReadOnly);
    std::atomic<bool> cancel{false};
    int chunks = 0;
    const ScriptCheck check = checkScript(
        buffer,
        {.countKinds = false, .chunkBytes = 100, .limits = {}},
        [&](qint64) {
            if (++chunks == 3) {
                cancel = true;
            }
        },
        &cancel);
    QVERIFY(check.cancelled);
    QVERIFY(!check.ok());
    QCOMPARE(check.bytes, 300);
}

void TestScriptCheck::anUnreadableDeviceIsAReadError() {
    QBuffer buffer; // never opened
    const ScriptCheck check = checkScript(buffer);
    QVERIFY(!check.ok());
    QVERIFY(!check.readError.isEmpty());
}

void TestScriptCheck::everyRefusalReadsAsASentenceWithItsLine() {
    using Reason = ScriptRefusal::Reason;
    for (const Reason reason : {Reason::TransactionControl,
                                Reason::MetaCommand,
                                Reason::Unterminated,
                                Reason::StatementTooLarge,
                                Reason::NeedsOwnTransaction,
                                Reason::NulByte}) {
        const bazashi::core::Error error =
            refusalError(ScriptRefusal{.reason = reason, .line = 4711, .what = "WHAT"});
        QCOMPARE(error.kind(), bazashi::core::ErrorKind::Input);
        QVERIFY2(error.message().contains(QStringLiteral("4711")), qPrintable(error.message()));
        QVERIFY(!error.nextAction().isEmpty());
    }
}

QTEST_GUILESS_MAIN(TestScriptCheck)
#include "tst_scriptcheck.moc"
