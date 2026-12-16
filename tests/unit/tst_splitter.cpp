// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every case here is ordinary SQL that a split-on-semicolon would get wrong.

#include <QTest>

#include "core/sql/Splitter.h"
#include "support/TestSupport.h"

using namespace bazashi::core::sql;

namespace {

QStringList texts(QStringView sql) {
    QStringList result;
    for (const Statement& statement : split(sql)) {
        result.append(statement.view(sql).toString());
    }
    return result;
}

} // namespace

class TestSplitter : public QObject {
    Q_OBJECT

private slots:
    void emptyInputYieldsNothing();
    void singleStatementWithoutSemicolon();
    void trailingSemicolonDoesNotCreateAnEmptyStatement();
    void semicolonInsideAStringLiteralIsNotASeparator();
    void doubledQuotesEscapeInsideStrings();
    void backslashEscapesOnlyApplyInEStrings();
    void semicolonInsideAQuotedIdentifier();
    void lineCommentsSwallowSemicolons();
    void blockCommentsNest();
    void dollarQuotedBodiesAreOneStatement();
    void taggedDollarQuotingIgnoresTheUntaggedForm();
    void dollarSignsThatAreNotQuotesAreLeftAlone();
    void dollarInsideAnIdentifierDoesNotOpenAQuote();
    void startLineIsTrackedForErrorReporting();
    void statementAtFindsTheStatementUnderTheCursor();
    void statementAtPrefersThePrecedingStatement();
    void statementAtOnLeadingWhitespaceFindsTheFirst();
    void unterminatedConstructsDoNotHang();
};

void TestSplitter::emptyInputYieldsNothing() {
    QVERIFY(split(QStringLiteral("")).empty());
    QVERIFY(split(QStringLiteral("   \n\t  ")).empty());
    QVERIFY(split(QStringLiteral("-- just a comment")).empty());
    QVERIFY(split(QStringLiteral(";;;")).empty());
}

void TestSplitter::singleStatementWithoutSemicolon() {
    QCOMPARE(texts(QStringLiteral("SELECT 1")), QStringList{QStringLiteral("SELECT 1")});
}

void TestSplitter::trailingSemicolonDoesNotCreateAnEmptyStatement() {
    QCOMPARE(texts(QStringLiteral("SELECT 1;")), QStringList{QStringLiteral("SELECT 1")});
    QCOMPARE(texts(QStringLiteral("SELECT 1;\n\n")), QStringList{QStringLiteral("SELECT 1")});
}

void TestSplitter::semicolonInsideAStringLiteralIsNotASeparator() {
    QCOMPARE(texts(QStringLiteral("SELECT 'a;b'")), QStringList{QStringLiteral("SELECT 'a;b'")});
}

void TestSplitter::doubledQuotesEscapeInsideStrings() {
    // 'it''s; fine' is one string containing a semicolon.
    QCOMPARE(texts(QStringLiteral("SELECT 'it''s; fine'")),
             QStringList{QStringLiteral("SELECT 'it''s; fine'")});
}

void TestSplitter::backslashEscapesOnlyApplyInEStrings() {
    // In an E-string a backslash escapes the quote, so the string continues.
    QCOMPARE(texts(QStringLiteral("SELECT E'a\\';b'")),
             QStringList{QStringLiteral("SELECT E'a\\';b'")});

    // In a plain string it does not: the quote closes, and the semicolon splits.
    const QStringList plain = texts(QStringLiteral("SELECT 'a\\';SELECT 2"));
    QCOMPARE(plain.size(), 2);
    QCOMPARE(plain.at(1), QStringLiteral("SELECT 2"));

    // "CASE" ends in E, but that E is part of an identifier, not a prefix.
    const QStringList notAPrefix = texts(QStringLiteral("SELECT CASE'a\\';SELECT 2"));
    QCOMPARE(notAPrefix.size(), 2);
}

void TestSplitter::semicolonInsideAQuotedIdentifier() {
    QCOMPARE(texts(QStringLiteral("SELECT * FROM \"odd;name\"")),
             QStringList{QStringLiteral("SELECT * FROM \"odd;name\"")});
    // Doubled double-quotes escape too.
    QCOMPARE(texts(QStringLiteral("SELECT \"a\"\";b\"")),
             QStringList{QStringLiteral("SELECT \"a\"\";b\"")});
}

void TestSplitter::lineCommentsSwallowSemicolons() {
    const QStringList result = texts(QStringLiteral("SELECT 1 -- a; comment\n, 2;\nSELECT 3"));
    QCOMPARE(result.size(), 2);
    QVERIFY(result.at(0).contains(QStringLiteral(", 2")));
    QCOMPARE(result.at(1), QStringLiteral("SELECT 3"));
}

void TestSplitter::blockCommentsNest() {
    // PostgreSQL block comments nest, unlike C. A non-nesting scanner would end
    // the comment at the first */ and then split on the semicolon after it.
    const QStringList result =
        texts(QStringLiteral("SELECT /* outer /* inner; */ still comment; */ 1"));
    QCOMPARE(result.size(), 1);
}

void TestSplitter::dollarQuotedBodiesAreOneStatement() {
    // The usual way to write a function body, and full of semicolons.
    const QString sql = QStringLiteral("CREATE FUNCTION f() RETURNS int AS $$\n"
                                       "BEGIN\n"
                                       "  RAISE NOTICE 'hi';\n"
                                       "  RETURN 1;\n"
                                       "END;\n"
                                       "$$ LANGUAGE plpgsql;\n"
                                       "SELECT f()");

    const QStringList result = texts(sql);
    QCOMPARE(result.size(), 2);
    QVERIFY(result.at(0).startsWith(QStringLiteral("CREATE FUNCTION")));
    QVERIFY(result.at(0).endsWith(QStringLiteral("LANGUAGE plpgsql")));
    QCOMPARE(result.at(1), QStringLiteral("SELECT f()"));
}

void TestSplitter::taggedDollarQuotingIgnoresTheUntaggedForm() {
    // $body$ ... $$ ... $body$ : the inner $$ must not close the outer tag.
    const QString sql = QStringLiteral("SELECT $body$ a $$ b; c $body$; SELECT 2");
    const QStringList result = texts(sql);
    QCOMPARE(result.size(), 2);
    QCOMPARE(result.at(1), QStringLiteral("SELECT 2"));
}

void TestSplitter::dollarSignsThatAreNotQuotesAreLeftAlone() {
    // $1 is a parameter placeholder, not the start of a dollar-quoted string.
    const QStringList result = texts(QStringLiteral("SELECT $1; SELECT 2"));
    QCOMPARE(result.size(), 2);
    QCOMPARE(result.at(0), QStringLiteral("SELECT $1"));
}

void TestSplitter::dollarInsideAnIdentifierDoesNotOpenAQuote() {
    // PostgreSQL allows `$` inside identifiers, so `a$b$` is one name. Read as
    // the tag `$b$`, it would swallow everything up to the next `$b$`.
    const QStringList result = texts(QStringLiteral("SELECT a$b$; SELECT 2; SELECT $b$ x $b$"));
    QCOMPARE(result.size(), 3);
    QCOMPARE(result.at(0), QStringLiteral("SELECT a$b$"));
    QCOMPARE(result.at(1), QStringLiteral("SELECT 2"));
}

void TestSplitter::startLineIsTrackedForErrorReporting() {
    const QString sql = QStringLiteral("SELECT 1;\n\n\nSELECT\n  2;\nSELECT 3");
    const std::vector<Statement> statements = split(sql);
    QCOMPARE(statements.size(), 3U);
    QCOMPARE(statements[0].firstLineOneBased, 1);
    QCOMPARE(statements[1].firstLineOneBased, 4);
    QCOMPARE(statements[2].firstLineOneBased, 6);
}

void TestSplitter::statementAtFindsTheStatementUnderTheCursor() {
    const QString sql = QStringLiteral("SELECT 1;\nSELECT 2;\nSELECT 3");

    QCOMPARE(statementAt(sql, 0)->view(sql).toString(), QStringLiteral("SELECT 1"));
    QCOMPARE(statementAt(sql, 12)->view(sql).toString(), QStringLiteral("SELECT 2"));
    QCOMPARE(statementAt(sql, sql.size())->view(sql).toString(), QStringLiteral("SELECT 3"));
}

void TestSplitter::statementAtPrefersThePrecedingStatement() {
    // Caret on the blank line after a query. Running nothing would be useless;
    // running the query above it is what the user meant.
    const QString sql = QStringLiteral("SELECT 1;\n\n\nSELECT 2;");
    const int blankLine = static_cast<int>(sql.indexOf(QStringLiteral("\n\n"))) + 1;

    QCOMPARE(statementAt(sql, blankLine)->view(sql).toString(), QStringLiteral("SELECT 1"));
}

void TestSplitter::statementAtOnLeadingWhitespaceFindsTheFirst() {
    const QString sql = QStringLiteral("\n\n   SELECT 1");
    QCOMPARE(statementAt(sql, 0)->view(sql).toString(), QStringLiteral("SELECT 1"));
    QVERIFY(!statementAt(QStringLiteral("   "), 1).has_value());
}

void TestSplitter::unterminatedConstructsDoNotHang() {
    // A user types faster than they close quotes. None of these may loop.
    QVERIFY(!split(QStringLiteral("SELECT 'unterminated")).empty());
    QVERIFY(!split(QStringLiteral("SELECT \"unterminated")).empty());
    QVERIFY(!split(QStringLiteral("SELECT $$unterminated")).empty());
    QVERIFY(!split(QStringLiteral("SELECT /* unterminated")).empty());
    QVERIFY(!split(QStringLiteral("SELECT E'unterminated\\")).empty());
}

QTEST_GUILESS_MAIN(TestSplitter)
#include "tst_splitter.moc"
