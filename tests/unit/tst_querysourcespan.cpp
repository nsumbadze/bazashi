// SPDX-License-Identifier: GPL-3.0-or-later
//
// Three coordinate systems meet in an error position and none of them agree.
// These tests are the reason the conversion exists at all.

#include <QTest>

#include "core/QuerySourceSpan.h"
#include "support/TestSupport.h"

using namespace bazashi::core;

class TestQuerySourceSpan : public QObject {
    Q_OBJECT

private slots:
    void absentPositionYieldsNoCaret();
    void firstCharacterMapsToTheSpanStart();
    void asciiPositionsAreOffsetByTheSpanStart();
    void bmpCharactersDoNotDrift();
    void supplementaryPlaneCharactersCountAsTwoUtf16Units();
    void linesAndColumnsAreRelativeToTheBuffer();
    void positionJustPastTheEndIsAccepted();
    void positionBeyondTheEndIsRefusedRatherThanClamped();
    void newlineNormalisationIsIdempotentAndTotal();
};

void TestQuerySourceSpan::absentPositionYieldsNoCaret() {
    QuerySourceSpan span;
    span.submittedText = QStringLiteral("SELECT 1");

    // PostgreSQL uses 0 for "no position". Treating it as an offset would put
    // the caret on the first character of every positionless error.
    QVERIFY(!span.locationFromPgPosition(0).has_value());
    QVERIFY(!span.locationFromPgPosition(-1).has_value());
}

void TestQuerySourceSpan::firstCharacterMapsToTheSpanStart() {
    QuerySourceSpan span;
    span.editorOffsetUtf16 = 100;
    span.submittedText = QStringLiteral("SELECT 1");

    const auto location = span.locationFromPgPosition(1);
    QVERIFY(location.has_value());
    // PostgreSQL is 1-based, Qt is 0-based. Position 1 is offset 0 within the
    // statement, which is offset 100 in the buffer.
    QCOMPARE(location->offsetUtf16, 100);
    QCOMPARE(location->columnOneBased, 1);
}

void TestQuerySourceSpan::asciiPositionsAreOffsetByTheSpanStart() {
    QuerySourceSpan span;
    span.editorOffsetUtf16 = 42;
    span.submittedText = QStringLiteral("SELECT * FROM slect");

    // "slect" starts at character 15 (1-based).
    const auto location = span.locationFromPgPosition(15);
    QVERIFY(location.has_value());
    QCOMPARE(location->offsetUtf16, 42 + 14);
}

void TestQuerySourceSpan::bmpCharactersDoNotDrift() {
    // Cyrillic and CJK are one UTF-16 unit each, so byte counting would drift
    // here even though unit counting does not. This pins the difference.
    const QString text = QStringLiteral("SELECT 'Привет', 'カタカナ', bad");
    QuerySourceSpan span;
    span.submittedText = text;

    const int pgPosition = static_cast<int>(text.indexOf(QStringLiteral("bad"))) + 1;
    const auto location = span.locationFromPgPosition(pgPosition);
    QVERIFY(location.has_value());
    QCOMPARE(location->offsetUtf16, text.indexOf(QStringLiteral("bad")));
    QCOMPARE(text.mid(location->offsetUtf16, 3), QStringLiteral("bad"));
}

void TestQuerySourceSpan::supplementaryPlaneCharactersCountAsTwoUtf16Units() {
    // The case that makes this whole struct necessary. An emoji is ONE
    // character to PostgreSQL and TWO UTF-16 units to Qt, so a naive cast puts
    // the caret one place further left for every emoji before the error.
    const QString text = QStringLiteral("SELECT '🐘🚀', bad");
    QuerySourceSpan span;
    span.submittedText = text;

    // Characters, as PostgreSQL counts them:
    //   S1 E2 L3 E4 C5 T6 _7 '8 🐘9 🚀10 '11 ,12 _13 b14 a15 d16
    // UTF-16 units, as Qt counts them: the two emoji occupy four, so 'b' is at
    // unit 15 while being character 14.
    const auto location = span.locationFromPgPosition(14);
    QVERIFY(location.has_value());

    const int expectedUtf16 = static_cast<int>(text.indexOf(QStringLiteral("bad")));
    QCOMPARE(expectedUtf16, 15);
    QCOMPARE(location->offsetUtf16, expectedUtf16);
    QCOMPARE(text.mid(location->offsetUtf16, 3), QStringLiteral("bad"));

    // Counting UTF-16 units as characters -- the bug this struct exists to
    // prevent -- would put the caret two units to the left, inside the string
    // literal, and progressively further left with every emoji.
    QuerySourceSpan naive;
    naive.submittedText = QStringLiteral("SELECT 'ab', bad"); // same length in characters
    QCOMPARE(naive.locationFromPgPosition(14)->offsetUtf16, 13);
    QVERIFY(location->offsetUtf16 != 13);
}

void TestQuerySourceSpan::linesAndColumnsAreRelativeToTheBuffer() {
    QuerySourceSpan span;
    span.editorOffsetUtf16 = 500;
    span.editorFirstLineOneBased = 7;
    span.submittedText = QStringLiteral("SELECT *\n  FROM slect\n WHERE x = 1");

    // "slect" is on the second line of the statement, which is buffer line 8.
    const int index = static_cast<int>(span.submittedText.indexOf(QStringLiteral("slect")));
    const auto location = span.locationFromPgPosition(index + 1);
    QVERIFY(location.has_value());
    QCOMPARE(location->lineOneBased, 8);
    QCOMPARE(location->columnOneBased, 8);
    QCOMPARE(location->offsetUtf16, 500 + index);
}

void TestQuerySourceSpan::positionJustPastTheEndIsAccepted() {
    QuerySourceSpan span;
    span.submittedText = QStringLiteral("SELECT");

    // This is what the server reports for "unexpected end of input", and the
    // caret belongs after the last character.
    const auto location = span.locationFromPgPosition(7);
    QVERIFY(location.has_value());
    QCOMPARE(location->offsetUtf16, 6);
}

void TestQuerySourceSpan::positionBeyondTheEndIsRefusedRatherThanClamped() {
    QuerySourceSpan span;
    span.submittedText = QStringLiteral("SELECT");

    // A caret confidently placed in the wrong spot is worse than no caret.
    QVERIFY(!span.locationFromPgPosition(8).has_value());
    QVERIFY(!span.locationFromPgPosition(9999).has_value());
}

void TestQuerySourceSpan::newlineNormalisationIsIdempotentAndTotal() {
    QCOMPARE(QuerySourceSpan::normalizeNewlines(QStringLiteral("a\r\nb\rc\nd")),
             QStringLiteral("a\nb\nc\nd"));

    const QString once = QuerySourceSpan::normalizeNewlines(QStringLiteral("a\r\nb"));
    QCOMPARE(QuerySourceSpan::normalizeNewlines(once), once);
}

QTEST_GUILESS_MAIN(TestQuerySourceSpan)
#include "tst_querysourcespan.moc"
