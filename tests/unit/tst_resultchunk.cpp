// SPDX-License-Identifier: GPL-3.0-or-later
#include <QTest>

#include "db/api/ResultChunk.h"
#include "support/TestSupport.h"

using namespace bazashi::db;

class TestResultChunk : public QObject {
    Q_OBJECT

private slots:
    void emptyChunkHasNoRows();
    void rowCountFollowsFromCellCount();
    void nullAndEmptyStringAreDifferentValues();
    void rawValueIsAViewIntoTheArenaNotACopy();
    void invalidUtf8IsFlaggedRatherThanSilentlyMangled();
    void binaryValuesRenderAsHexLiterals();
    void outOfRangeAccessIsSafe();
    void reserveMeansAppendingDoesNotReallocate();
};

void TestResultChunk::emptyChunkHasNoRows() {
    const ResultChunk chunk(3);
    QCOMPARE(chunk.columnCount(), 3);
    QCOMPARE(chunk.rowCount(), 0);
    QVERIFY(chunk.isEmpty());
}

void TestResultChunk::rowCountFollowsFromCellCount() {
    ResultChunk chunk(2);
    chunk.appendValue("a", 1, false);
    chunk.appendValue("b", 1, false);
    chunk.appendValue("c", 1, false);
    chunk.appendValue("d", 1, false);

    QCOMPARE(chunk.rowCount(), 2);
    QCOMPARE(chunk.value(0, 0).text, QStringLiteral("a"));
    QCOMPARE(chunk.value(1, 1).text, QStringLiteral("d"));
}

void TestResultChunk::nullAndEmptyStringAreDifferentValues() {
    // A client that conflates these is unusable for debugging data: "why is
    // this column empty" has two completely different answers.
    ResultChunk chunk(2);
    chunk.appendNull();
    chunk.appendValue("", 0, false);

    QVERIFY(chunk.isNull(0, 0));
    QVERIFY(!chunk.isNull(0, 1));

    const CellValue nullValue = chunk.value(0, 0);
    QVERIFY(nullValue.isNull);
    QVERIFY(nullValue.text.isEmpty());

    const CellValue emptyValue = chunk.value(0, 1);
    QVERIFY(!emptyValue.isNull);
    QVERIFY(emptyValue.text.isEmpty());
}

void TestResultChunk::rawValueIsAViewIntoTheArenaNotACopy() {
    ResultChunk chunk(1);
    chunk.appendValue("hello", 5, false);

    const QByteArrayView view = chunk.rawValue(0, 0);
    QCOMPARE(view.size(), 5);
    QCOMPARE(QByteArray(view.data(), view.size()), QByteArray("hello"));
}

void TestResultChunk::invalidUtf8IsFlaggedRatherThanSilentlyMangled() {
    // QString::fromUtf8 substitutes replacement characters without saying so.
    // A value that quietly becomes something else is worse than one that
    // admits it could not be decoded.
    ResultChunk chunk(2);
    const char invalid[] = "\xff\xfe\x00";
    chunk.appendValue(invalid, 2, false);
    chunk.appendValue("ok", 2, false);

    const CellValue bad = chunk.value(0, 0);
    QVERIFY(bad.invalidEncoding);
    QVERIFY(!bad.isNull);

    const CellValue good = chunk.value(0, 1);
    QVERIFY(!good.invalidEncoding);
    QCOMPARE(good.text, QStringLiteral("ok"));
}

void TestResultChunk::binaryValuesRenderAsHexLiterals() {
    ResultChunk chunk(1);
    const char bytes[] = "\xde\xad\xbe\xef";
    chunk.appendValue(bytes, 4, true);

    const CellValue value = chunk.value(0, 0);
    QVERIFY(value.isBinary);
    // Rendered the way psql does, so it can be pasted back into a query.
    QCOMPARE(value.text, QStringLiteral("\\xdeadbeef"));
}

void TestResultChunk::outOfRangeAccessIsSafe() {
    // The model asks for cells during scrolling, and a resize race can outrun
    // the data by a row. That must not be a crash.
    ResultChunk chunk(2);
    chunk.appendValue("a", 1, false);
    chunk.appendValue("b", 1, false);

    QVERIFY(chunk.isNull(5, 0));
    QVERIFY(chunk.isNull(0, 9));
    QVERIFY(chunk.isNull(-1, 0));
    QVERIFY(chunk.value(5, 0).isNull);
    QVERIFY(chunk.rawValue(5, 0).isEmpty());
}

void TestResultChunk::reserveMeansAppendingDoesNotReallocate() {
    // The performance budget is stated as three allocations per chunk. That
    // only holds if reserve() actually prevents growth during the fill, so the
    // arena address is checked to be stable across every append.
    ResultChunk chunk(4);
    chunk.reserve(1000, 64 * 1024);

    chunk.appendValue("seed", 4, false);
    const char* arenaStart = chunk.rawValue(0, 0).data();

    for (int i = 0; i < 1000 * 4 - 1; ++i) {
        chunk.appendValue("0123456789", 10, false);
    }

    QCOMPARE(chunk.rowCount(), 1000);
    QCOMPARE(chunk.rawValue(0, 0).data(), arenaStart);
}

QTEST_GUILESS_MAIN(TestResultChunk)
#include "tst_resultchunk.moc"
