// SPDX-License-Identifier: GPL-3.0-or-later
//
// Running several statements from a console: in order, one at a time, and
// never past the first failure or a cancel. The console wires this to a real
// connection; tst_consolebatch proves that end to end.

#include <QTest>

#include "core/StatementBatch.h"
#include "support/TestSupport.h"

using namespace bazashi::core;
using namespace std::chrono_literals;

namespace {

QuerySourceSpan selection(const QString& text, int offset = 0, int firstLine = 1) {
    QuerySourceSpan span;
    span.submittedText = text;
    span.editorOffsetUtf16 = offset;
    span.editorLengthUtf16 = static_cast<int>(text.size());
    span.editorFirstLineOneBased = firstLine;
    return span;
}

StatementBatch batchOf(int statements) {
    QStringList texts;
    for (int index = 1; index <= statements; ++index) {
        texts.append(QStringLiteral("SELECT %1").arg(index));
    }
    return StatementBatch(StatementBatch::split(selection(texts.join(QStringLiteral(";\n")))));
}

} // namespace

class TestStatementBatch : public QObject {
    Q_OBJECT

private slots:
    void splitGivesEachStatementItsOwnSpan();
    void anErrorInALaterStatementLandsOnThatStatement();
    void splitIgnoresCommentsAndEmptyStatements();
    void runsEveryStatementInOrder();
    void theFirstFailureStopsTheBatch();
    void aCancelledStatementStopsTheBatch();
    void aCancelThatArrivesTooLateStillSendsNothingMore();
    void aCancelAfterTheLastStatementChangesNothing();
    void countsOnlyTheStatementsThatReturnedRows();
    void anEmptyBatchIsOverAtOnce();
};

void TestStatementBatch::splitGivesEachStatementItsOwnSpan() {
    // The selection starts at offset 100 on editor line 5, as it would when
    // the user selects from the middle of a console.
    const QString text = QStringLiteral("select 1;\n\nselect 'two';\n-- third\nselect 3");
    const QList<QuerySourceSpan> spans = StatementBatch::split(selection(text, 100, 5));

    QCOMPARE(spans.size(), 3);
    QCOMPARE(spans.at(0).submittedText, QStringLiteral("select 1"));
    QCOMPARE(spans.at(0).editorOffsetUtf16, 100);
    QCOMPARE(spans.at(0).editorFirstLineOneBased, 5);

    QCOMPARE(spans.at(1).submittedText, QStringLiteral("select 'two'"));
    QCOMPARE(spans.at(1).editorOffsetUtf16, 100 + static_cast<int>(text.indexOf(u"select 'two'")));
    QCOMPARE(spans.at(1).editorLengthUtf16, 12);
    QCOMPARE(spans.at(1).editorFirstLineOneBased, 7);

    QCOMPARE(spans.at(2).submittedText, QStringLiteral("select 3"));
    QCOMPARE(spans.at(2).editorFirstLineOneBased, 9);
}

void TestStatementBatch::anErrorInALaterStatementLandsOnThatStatement() {
    // The server counts positions in the statement it was sent. Mapped through
    // the batch's span, position 8 of the second statement is "nope" in the
    // editor -- not the eighth character of the selection.
    const QString text = QStringLiteral("SELECT 1;\nSELECT nope;");
    const QList<QuerySourceSpan> spans = StatementBatch::split(selection(text, 40, 3));
    QCOMPARE(spans.size(), 2);

    const auto location = spans.at(1).locationFromPgPosition(8);
    QVERIFY(location.has_value());
    QCOMPARE(location->offsetUtf16, 40 + static_cast<int>(text.indexOf(u"nope")));
    QCOMPARE(location->lineOneBased, 4);
}

void TestStatementBatch::splitIgnoresCommentsAndEmptyStatements() {
    const QList<QuerySourceSpan> spans = StatementBatch::split(
        selection(QStringLiteral("-- only a comment\n;;\nSELECT 1; /* trailing */ ;")));
    QCOMPARE(spans.size(), 1);
    QCOMPARE(spans.at(0).submittedText, QStringLiteral("SELECT 1"));
}

void TestStatementBatch::runsEveryStatementInOrder() {
    StatementBatch batch = batchOf(3);
    QCOMPARE(batch.size(), 3);

    QStringList sent;
    while (const auto statement = batch.current()) {
        sent.append(statement->submittedText);
        QCOMPARE(batch.currentNumber(), sent.size());
        const bool more = batch.finish(StatementBatch::Outcome::Succeeded, true, 10ms);
        QCOMPARE(more, sent.size() < 3);
    }

    QCOMPARE(
        sent,
        QStringList(
            {QStringLiteral("SELECT 1"), QStringLiteral("SELECT 2"), QStringLiteral("SELECT 3")}));
    QVERIFY(batch.isOver());
    QVERIFY(!batch.stoppedBy().has_value());
    QCOMPARE(batch.finished(), 3);
    QCOMPARE(batch.notSent(), 0);
    QCOMPARE(batch.elapsed(), std::chrono::microseconds(30ms));
}

void TestStatementBatch::theFirstFailureStopsTheBatch() {
    StatementBatch batch = batchOf(3);

    QVERIFY(batch.finish(StatementBatch::Outcome::Succeeded, true, 1ms));
    QCOMPARE(batch.current()->submittedText, QStringLiteral("SELECT 2"));
    QVERIFY(!batch.finish(StatementBatch::Outcome::Failed, false, 1ms));

    QVERIFY(batch.isOver());
    QVERIFY(!batch.current().has_value());
    QCOMPARE(batch.stoppedBy(), StatementBatch::Outcome::Failed);
    QCOMPARE(batch.finished(), 2);
    QCOMPARE(batch.notSent(), 1);

    // Nothing more, however it is asked.
    QVERIFY(!batch.finish(StatementBatch::Outcome::Succeeded, true, 1ms));
    QCOMPARE(batch.finished(), 2);
}

void TestStatementBatch::aCancelledStatementStopsTheBatch() {
    StatementBatch batch = batchOf(3);
    batch.cancel();
    QVERIFY(!batch.finish(StatementBatch::Outcome::Cancelled, false, 1ms));
    QCOMPARE(batch.stoppedBy(), StatementBatch::Outcome::Cancelled);
    QCOMPARE(batch.notSent(), 2);
}

void TestStatementBatch::aCancelThatArrivesTooLateStillSendsNothingMore() {
    // Esc pressed as the first statement finishes: the server says it
    // succeeded, and the second must still not be sent.
    StatementBatch batch = batchOf(3);
    batch.cancel();
    QVERIFY(!batch.finish(StatementBatch::Outcome::Succeeded, true, 1ms));
    QCOMPARE(batch.stoppedBy(), StatementBatch::Outcome::Cancelled);
    QVERIFY(!batch.current().has_value());
    QCOMPARE(batch.finished(), 1);
    QCOMPARE(batch.notSent(), 2);
}

void TestStatementBatch::aCancelAfterTheLastStatementChangesNothing() {
    StatementBatch batch = batchOf(1);
    batch.cancel();
    QVERIFY(!batch.finish(StatementBatch::Outcome::Succeeded, true, 1ms));
    QVERIFY(!batch.stoppedBy().has_value());
    QCOMPARE(batch.notSent(), 0);
}

void TestStatementBatch::countsOnlyTheStatementsThatReturnedRows() {
    StatementBatch batch = batchOf(3);
    QVERIFY(batch.finish(StatementBatch::Outcome::Succeeded, false, 1ms));
    QVERIFY(batch.finish(StatementBatch::Outcome::Succeeded, true, 1ms));
    QVERIFY(!batch.finish(StatementBatch::Outcome::Succeeded, false, 1ms));
    QCOMPARE(batch.results(), 1);
    QCOMPARE(batch.finished(), 3);
}

void TestStatementBatch::anEmptyBatchIsOverAtOnce() {
    StatementBatch batch(StatementBatch::split(selection(QStringLiteral("  -- nothing\n"))));
    QCOMPARE(batch.size(), 0);
    QVERIFY(batch.isOver());
    QVERIFY(!batch.current().has_value());
}

QTEST_GUILESS_MAIN(TestStatementBatch)
#include "tst_statementbatch.moc"
