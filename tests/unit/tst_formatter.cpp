// SPDX-License-Identifier: GPL-3.0-or-later
//
// Laying a statement out.
//
// A formatter that rewrites a statement is one people stop trusting with
// anything they did not write themselves, so almost every test here is about
// what it leaves alone: literals, comments, dollar-quoted bodies, identifier
// case, and the order of everything.

#include <QTest>

#include "core/sql/Formatter.h"
#include "support/TestSupport.h"

using namespace bazashi::core::sql;

class TestFormatter : public QObject {
    Q_OBJECT

private slots:
    void clausesGoOnTheirOwnLines();
    void keywordsAreUpperCasedAndIdentifiersAreNot();
    void andAndOrAreIndentedUnderTheirClause();
    void aSubqueryStaysWhereItIs();
    void aStringLiteralIsNeverTouched();
    void aCommentIsNeverTouched();
    void aDollarQuotedBodyIsNeverTouched();
    void punctuationHugsWhatItFollows();
    void severalStatementsEachGetTheirOwnLine();
    void formattingTwiceChangesNothingFurther();
    void nothingIsLostOrReordered();
    void emptyInputComesBackEmpty();
};

void TestFormatter::clausesGoOnTheirOwnLines() {
    QCOMPARE(format(QStringLiteral("select a, b from t where x = 1 order by a")),
             QStringLiteral("SELECT a, b\nFROM t\nWHERE x = 1\nORDER BY a"));
}

void TestFormatter::keywordsAreUpperCasedAndIdentifiersAreNot() {
    // An identifier's case can matter -- "MyTable" is not MyTable -- and the
    // formatter has no way to know which, so it never touches one.
    QCOMPARE(format(QStringLiteral("select MyCol from MySchema.MyTable")),
             QStringLiteral("SELECT MyCol\nFROM MySchema.MyTable"));
}

void TestFormatter::andAndOrAreIndentedUnderTheirClause() {
    QCOMPARE(format(QStringLiteral("select * from t where a = 1 and b = 2 or c = 3")),
             QStringLiteral("SELECT *\nFROM t\nWHERE a = 1\n  AND b = 2\n  OR c = 3"));
}

void TestFormatter::aSubqueryStaysWhereItIs() {
    // A SELECT inside brackets is a subquery. Breaking it out to column zero
    // reads as a second statement, which is worse than not formatting it.
    QCOMPARE(
        format(QStringLiteral("select * from t where id in (select id from other where x = 1)")),
        QStringLiteral("SELECT *\nFROM t\nWHERE id IN (SELECT id FROM other WHERE x = 1)"));
}

void TestFormatter::aStringLiteralIsNeverTouched() {
    // Every word in here looks like a keyword and none of them is one.
    QCOMPARE(format(QStringLiteral("select 'select from where' as x")),
             QStringLiteral("SELECT 'select from where' AS x"));
    // And a doubled quote does not end the string.
    QCOMPARE(format(QStringLiteral("select 'it''s from here'")),
             QStringLiteral("SELECT 'it''s from here'"));
}

void TestFormatter::aCommentIsNeverTouched() {
    const QString formatted = format(QStringLiteral("select a -- pick from t\nfrom t"));
    QVERIFY2(formatted.contains(QStringLiteral("-- pick from t")), qPrintable(formatted));
    QVERIFY2(!formatted.contains(QStringLiteral("-- pick FROM t")),
             "a comment must not be case-folded");

    const QString block = format(QStringLiteral("select /* from where */ a from t"));
    QVERIFY2(block.contains(QStringLiteral("/* from where */")), qPrintable(block));
}

void TestFormatter::aDollarQuotedBodyIsNeverTouched() {
    // The body of a function is where a formatter that guesses does the most
    // damage, and it is not SQL the outer statement is allowed to reshape.
    const QString body = QStringLiteral("do $$ begin select from where; end $$");
    const QString formatted = format(body);
    QVERIFY2(formatted.contains(QStringLiteral("$$ begin select from where; end $$")),
             qPrintable(formatted));
}

void TestFormatter::punctuationHugsWhatItFollows() {
    QCOMPARE(format(QStringLiteral("select a , b , c from t")),
             QStringLiteral("SELECT a, b, c\nFROM t"));
    QCOMPARE(format(QStringLiteral("select count( * ) from t")),
             QStringLiteral("SELECT count(*)\nFROM t"));
}

void TestFormatter::severalStatementsEachGetTheirOwnLine() {
    QCOMPARE(format(QStringLiteral("select 1; select 2;")), QStringLiteral("SELECT 1;\nSELECT 2;"));
}

void TestFormatter::formattingTwiceChangesNothingFurther() {
    // The property that makes a format command safe to press twice.
    for (const QString& input : {QStringLiteral("select a, b from t where x = 1 and y = 2"),
                                 QStringLiteral("insert into t (a, b) values (1, 'x') returning a"),
                                 QStringLiteral("select * from a join b on a.id = b.id")}) {
        const QString once = format(input);
        QCOMPARE(format(once), once);
    }
}

void TestFormatter::nothingIsLostOrReordered() {
    // The whole contract: only whitespace and keyword case may change. Strip
    // both from the input and the output and they must be identical.
    const QString input =
        QStringLiteral("select t.a, t.b, 'lit' from schema.table t join other o on o.id = t.id "
                       "where t.x = 1 and o.y is not null order by t.a desc limit 10");

    const auto squash = [](const QString& text) {
        return text.simplified().remove(QLatin1Char(' ')).toLower();
    };
    QCOMPARE(squash(format(input)), squash(input));
}

void TestFormatter::emptyInputComesBackEmpty() {
    QCOMPARE(format(QString()), QString());
    QCOMPARE(format(QStringLiteral("   \n  ")), QString());
}

QTEST_GUILESS_MAIN(TestFormatter)
#include "tst_formatter.moc"
