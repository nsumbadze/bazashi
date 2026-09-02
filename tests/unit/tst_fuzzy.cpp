// SPDX-License-Identifier: GPL-3.0-or-later
//
// The palette's ranking is the whole reason the Enter key is safe to press
// without looking, so the ordering cases here are the point of the file --
// "does it match at all" is the easy half.

#include <QTest>

#include "core/Fuzzy.h"
#include "support/TestSupport.h"

using bazashi::core::fuzzyMatch;
using bazashi::core::fuzzyMatches;

namespace {

int scoreOf(const QString& query, const QString& text) {
    const auto match = fuzzyMatch(query, text);
    return match ? match->score : -1;
}

QList<qsizetype> positionsOf(const QString& query, const QString& text) {
    const auto match = fuzzyMatch(query, text);
    return match ? match->positions : QList<qsizetype>{};
}

} // namespace

class TestFuzzy : public QObject {
    Q_OBJECT

private slots:
    void init();

    void emptyQueryMatchesEverything();
    void aQueryLongerThanTheTextCannotMatch();
    void nonSubsequenceDoesNotMatch();
    void matchingIsCaseInsensitive();
    void positionsPointAtTheMatchedCharacters();
    void initialsOutrankLettersInsideWords();
    void consecutiveRunsOutrankScatteredLetters();
    void earlierMatchesOutrankLaterOnes();
    void exactCaseBreaksATie();
    void positionsAreConsistentWithTheReportedScore();
    void nonAsciiTitlesMatch();
    void theYesNoMatcherAgreesWithTheScoringOne();
    void theYesNoMatcherAgreesWithTheScoringOne_data();
};

void TestFuzzy::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestFuzzy::emptyQueryMatchesEverything() {
    const auto match = fuzzyMatch(QString(), QStringLiteral("Run statement"));
    QVERIFY(match.has_value());
    QCOMPARE(match->score, 0);
    QVERIFY(match->positions.isEmpty());
}

void TestFuzzy::aQueryLongerThanTheTextCannotMatch() {
    QVERIFY(!fuzzyMatch(QStringLiteral("run statement"), QStringLiteral("run")).has_value());
    QVERIFY(!fuzzyMatch(QStringLiteral("x"), QString()).has_value());
}

void TestFuzzy::nonSubsequenceDoesNotMatch() {
    // Every letter is present, but not in order.
    QVERIFY(!fuzzyMatch(QStringLiteral("nur"), QStringLiteral("run")).has_value());
    QVERIFY(!fuzzyMatch(QStringLiteral("rz"), QStringLiteral("run")).has_value());
}

void TestFuzzy::matchingIsCaseInsensitive() {
    QVERIFY(fuzzyMatch(QStringLiteral("CP"), QStringLiteral("Command palette")).has_value());
    QVERIFY(fuzzyMatch(QStringLiteral("cp"), QStringLiteral("COMMAND PALETTE")).has_value());
}

void TestFuzzy::positionsPointAtTheMatchedCharacters() {
    // "Command palette": C at 0, p at 8.
    QCOMPARE(positionsOf(QStringLiteral("cp"), QStringLiteral("Command palette")),
             (QList<qsizetype>{0, 8}));
}

void TestFuzzy::initialsOutrankLettersInsideWords() {
    // A greedy left-to-right matcher takes the "p" of "Copy" and ranks these
    // the other way round, which is the bug this scoring exists to avoid.
    QVERIFY(scoreOf(QStringLiteral("cp"), QStringLiteral("Command palette")) >
            scoreOf(QStringLiteral("cp"), QStringLiteral("Copy cell value")));
}

void TestFuzzy::consecutiveRunsOutrankScatteredLetters() {
    QVERIFY(scoreOf(QStringLiteral("run"), QStringLiteral("Run statement")) >
            scoreOf(QStringLiteral("run"), QStringLiteral("Rename unique index")));
}

void TestFuzzy::earlierMatchesOutrankLaterOnes() {
    QVERIFY(scoreOf(QStringLiteral("tab"), QStringLiteral("Tab settings")) >
            scoreOf(QStringLiteral("tab"), QStringLiteral("Close the current tab")));
}

void TestFuzzy::exactCaseBreaksATie() {
    // Same shape, same positions, differing only in case.
    QVERIFY(scoreOf(QStringLiteral("R"), QStringLiteral("Run")) >
            scoreOf(QStringLiteral("R"), QStringLiteral("run")));
}

void TestFuzzy::positionsAreConsistentWithTheReportedScore() {
    // The positions are drawn as underlines, so they must describe the same
    // match the score was computed for -- ascending, in range, and spelling
    // the query back out.
    const QStringList texts = {QStringLiteral("Command palette"),
                               QStringLiteral("Run statement"),
                               QStringLiteral("New connection…"),
                               QStringLiteral("Close tab")};
    const QStringList queries = {QStringLiteral("cp"),
                                 QStringLiteral("rst"),
                                 QStringLiteral("nc"),
                                 QStringLiteral("ct"),
                                 QStringLiteral("e"),
                                 QStringLiteral("an")};

    for (const QString& text : texts) {
        for (const QString& query : queries) {
            const auto match = fuzzyMatch(query, text);
            if (!match) {
                continue;
            }
            QCOMPARE(match->positions.size(), query.size());
            QString spelled;
            qsizetype previous = -1;
            for (qsizetype i = 0; i < match->positions.size(); ++i) {
                const qsizetype position = match->positions[i];
                QVERIFY2(position > previous,
                         qPrintable(
                             QStringLiteral("%1 in %2: positions not ascending").arg(query, text)));
                QVERIFY(position >= 0 && position < text.size());
                previous = position;
                spelled.append(text.at(position));
            }
            QCOMPARE(spelled.toCaseFolded(), query.toCaseFolded());
        }
    }
}

void TestFuzzy::nonAsciiTitlesMatch() {
    // Titles carry an ellipsis and, once translated, letters outside ASCII.
    const auto match = fuzzyMatch(QStringLiteral("nc"), QStringLiteral("New connection…"));
    QVERIFY(match.has_value());
    QCOMPARE(match->positions, (QList<qsizetype>{0, 4}));

    // "Запрос параметров": З at 0, the п that starts the second word at 7.
    const auto cyrillic = fuzzyMatch(QStringLiteral("зп"), QStringLiteral("Запрос параметров"));
    QVERIFY(cyrillic.has_value());
    QCOMPARE(cyrillic->positions, (QList<qsizetype>{0, 7}));
}

void TestFuzzy::theYesNoMatcherAgreesWithTheScoringOne_data() {
    QTest::addColumn<QString>("query");
    QTest::addColumn<QString>("text");

    QTest::newRow("exact") << QStringLiteral("orders") << QStringLiteral("orders");
    QTest::newRow("prefix") << QStringLiteral("ord") << QStringLiteral("orders");
    QTest::newRow("scattered") << QStringLiteral("aulh")
                               << QStringLiteral("admin_user_login_histories");
    QTest::newRow("case differs") << QStringLiteral("AULH")
                                  << QStringLiteral("admin_user_login_histories");
    QTest::newRow("out of order") << QStringLiteral("hlua")
                                  << QStringLiteral("admin_user_login_histories");
    QTest::newRow("absent letter") << QStringLiteral("zzz") << QStringLiteral("orders");
    QTest::newRow("longer than text") << QStringLiteral("ordersorders") << QStringLiteral("orders");
    QTest::newRow("empty query") << QString() << QStringLiteral("orders");
    QTest::newRow("empty text") << QStringLiteral("a") << QString();
    QTest::newRow("both empty") << QString() << QString();
    QTest::newRow("repeated letters") << QStringLiteral("aa") << QStringLiteral("banana");
    QTest::newRow("not enough repeats") << QStringLiteral("aaaa") << QStringLiteral("banana");
    QTest::newRow("unicode") << QStringLiteral("тб") << QStringLiteral("таблица");
}

void TestFuzzy::theYesNoMatcherAgreesWithTheScoringOne() {
    // The property that makes it safe to use the cheap one in the sidebar: if
    // the two ever disagreed, a row would be hidden that the palette would
    // show, or the reverse -- and nothing in the interface would explain it.
    QFETCH(QString, query);
    QFETCH(QString, text);

    QCOMPARE(fuzzyMatches(query, text), fuzzyMatch(query, text).has_value());
}

QTEST_GUILESS_MAIN(TestFuzzy)
#include "tst_fuzzy.moc"
