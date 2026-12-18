// SPDX-License-Identifier: GPL-3.0-or-later
//
// How many terminal columns text takes.
//
// The count a text table pads by. `QString::size()` counts UTF-16 units, which
// is right for ASCII and Georgian and wrong in both directions elsewhere: a CJK
// ideograph is one unit and two columns, a combining accent is one unit and no
// columns, and a musical symbol outside the BMP is two units and one column.

#include <QTest>

#include "core/TextWidth.h"
#include "support/TestSupport.h"

using bazashi::core::terminalWidth;

class TestTextWidth : public QObject {
    Q_OBJECT

private slots:
    void init();

    void widths_data();
    void widths();
    void tableBoundariesAreInclusive();
};

void TestTextWidth::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestTextWidth::widths_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<qsizetype>("columns");

    QTest::newRow("empty") << QString() << qsizetype{0};
    QTest::newRow("ascii") << QStringLiteral("league_name") << qsizetype{11};
    // Georgian is one column a letter, like Latin: the case the UTF-16 count
    // gets right, and the one that must stay right.
    QTest::newRow("georgian") << QStringLiteral("ქართული ლიგა") << qsizetype{12};
    QTest::newRow("georgian mtavruli") << QStringLiteral("ᲡᲐᲥᲐᲠᲗᲕᲔᲚᲝ") << qsizetype{10};
    QTest::newRow("precomposed accent") << QStringLiteral("Ñandú") << qsizetype{5};
    QTest::newRow("cyrillic") << QStringLiteral("Лига") << qsizetype{4};
    // Two columns a character, one UTF-16 unit each.
    QTest::newRow("cjk") << QStringLiteral("日本語") << qsizetype{6};
    QTest::newRow("hangul") << QStringLiteral("한국") << qsizetype{4};
    QTest::newRow("kana") << QStringLiteral("カタカナ") << qsizetype{8};
    QTest::newRow("fullwidth latin") << QStringLiteral("ＡＢ") << qsizetype{4};
    QTest::newRow("ideographic space") << QStringLiteral("\u3000") << qsizetype{2};
    // A combining accent adds a unit and no column.
    QTest::newRow("combining acute") << QStringLiteral("e\u0301") << qsizetype{1};
    QTest::newRow("combining over cjk") << QStringLiteral("日\u0301") << qsizetype{2};
    // Emoji: one in the BMP (one unit, two columns), one beyond it (a pair).
    QTest::newRow("bmp emoji") << QStringLiteral("\u26BD") << qsizetype{2};
    QTest::newRow("astral emoji") << QStringLiteral("a\U0001F600b") << qsizetype{4};
    // A text-presentation symbol in the emoji block is one column.
    QTest::newRow("text symbol in emoji block") << QStringLiteral("\U0001F321") << qsizetype{1};
    // A surrogate pair is one code point, measured once: two units, one
    // column for the G clef, two for a CJK extension B ideograph.
    QTest::newRow("surrogate pair, narrow") << QStringLiteral("\U0001D11E") << qsizetype{1};
    QTest::newRow("surrogate pair, wide") << QStringLiteral("\U00020000") << qsizetype{2};
    QTest::newRow("unpaired high surrogate")
        << QString(QChar(0xD83D)) + QLatin1Char('x') << qsizetype{2};
    QTest::newRow("unpaired low surrogate") << QString(QChar(0xDE00)) << qsizetype{1};
    // Invisible things take no room.
    QTest::newRow("zero-width joiner") << QStringLiteral("a\u200Db") << qsizetype{2};
    QTest::newRow("zero-width space") << QStringLiteral("a\u200Bb") << qsizetype{2};
    QTest::newRow("variation selector") << QStringLiteral("\u2764\uFE0F") << qsizetype{1};
    QTest::newRow("control character") << QStringLiteral("a\u0001b") << qsizetype{2};
    QTest::newRow("soft hyphen is shown") << QStringLiteral("a\u00ADb") << qsizetype{3};
    // A Hangul syllable spelled out of jamo draws as one block.
    QTest::newRow("decomposed hangul") << QStringLiteral("\u1100\u1161\u11A8") << qsizetype{2};
}

void TestTextWidth::widths() {
    QFETCH(QString, text);
    QFETCH(qsizetype, columns);
    QCOMPARE(terminalWidth(text), columns);
}

void TestTextWidth::tableBoundariesAreInclusive() {
    // The wide table is a list of closed ranges searched by their start. An
    // off-by-one there shows up only at the edges, so check them directly.
    QCOMPARE(terminalWidth(char32_t{0x10FF}), 1); // last Georgian letter
    QCOMPARE(terminalWidth(char32_t{0x1100}), 2); // first Hangul initial
    QCOMPARE(terminalWidth(char32_t{0x115F}), 2);
    QCOMPARE(terminalWidth(char32_t{0x1160}), 0);
    QCOMPARE(terminalWidth(char32_t{0x4DFF}), 1); // a hexagram, between ranges
    QCOMPARE(terminalWidth(char32_t{0x4E00}), 2);
    QCOMPARE(terminalWidth(char32_t{0x9FFF}), 2);
    QCOMPARE(terminalWidth(char32_t{0xFF60}), 2);
    QCOMPARE(terminalWidth(char32_t{0xFF61}), 1); // halfwidth katakana punctuation
    QCOMPARE(terminalWidth(char32_t{0x3FFFD}), 2);
    QCOMPARE(terminalWidth(char32_t{0x40000}), 1);
    QCOMPARE(terminalWidth(char32_t{0x0041}), 1); // before the first range
}

QTEST_GUILESS_MAIN(TestTextWidth)
#include "tst_textwidth.moc"
