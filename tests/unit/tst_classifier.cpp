// SPDX-License-Identifier: GPL-3.0-or-later
//
// The classifier decides which statements get a confirmation prompt on a
// production connection. Every case here is ordinary SQL that a first-word
// match would get wrong, plus the two that matter most: a statement it cannot
// read must fail *closed*, and `EXPLAIN ANALYZE DELETE` must be understood to
// run the delete.

#include <QTest>

#include "core/sql/Classifier.h"
#include "support/TestSupport.h"

using bazashi::core::sql::classify;
using bazashi::core::sql::StatementKind;

class TestClassifier : public QObject {
    Q_OBJECT

private slots:
    void init();

    void plainVerbsAreRecognised();
    void caseAndWhitespaceDoNotMatter();
    void aLeadingCommentDoesNotHideTheVerb();
    void aLeadingCteDoesNotHideTheVerb();
    void aVerbInsideAStringIsNotTheStatementsVerb();
    void aDollarQuotedBodyIsNotScannedForVerbs();
    void explainIsAReadButExplainAnalyzeIsNot();
    void copyWritesOnlyWhenItReadsFromSomewhere();
    void updatesAndDeletesWithoutAWhereAreCalledOut();
    void aWhereInsideASubqueryDoesNotQualifyTheDelete();
    void sessionStatementsChangeNothing();
    void anUnrecognisedStatementFailsClosed();
    void aWriteHiddenInsideAnotherStatementIsStillOne_data();
    void aWriteHiddenInsideAnotherStatementIsStillOne();
    void aWordThatOnlyLooksLikeAWriteIsNotOne_data();
    void aWordThatOnlyLooksLikeAWriteIsNotOne();
    void anInnerDeleteWithoutAWhereIsCalledOut();
    void anEmptyStatementIsHarmless();
};

void TestClassifier::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestClassifier::plainVerbsAreRecognised() {
    QCOMPARE(classify(QStringLiteral("SELECT 1")).kind, StatementKind::Read);
    QCOMPARE(classify(QStringLiteral("INSERT INTO t VALUES (1)")).kind, StatementKind::Write);
    QCOMPARE(classify(QStringLiteral("CREATE TABLE t (n int)")).kind, StatementKind::Structure);
    QCOMPARE(classify(QStringLiteral("DROP TABLE t")).kind, StatementKind::Destructive);
    QCOMPARE(classify(QStringLiteral("TRUNCATE t")).kind, StatementKind::Destructive);
    QCOMPARE(classify(QStringLiteral("GRANT SELECT ON t TO bob")).kind, StatementKind::Permission);
    QCOMPARE(classify(QStringLiteral("VACUUM ANALYZE")).kind, StatementKind::Utility);

    QVERIFY(!classify(QStringLiteral("SELECT 1")).changesAnything());
    QVERIFY(classify(QStringLiteral("DROP TABLE t")).changesAnything());
    // A DO block can do anything at all, so it counts as changing something.
    QVERIFY(classify(QStringLiteral("DO $$ BEGIN END $$")).changesAnything());
}

void TestClassifier::caseAndWhitespaceDoNotMatter() {
    QCOMPARE(classify(QStringLiteral("  \n\t delete from t where id = 1")).kind,
             StatementKind::Write);
    QCOMPARE(classify(QStringLiteral("DrOp TaBlE t")).kind, StatementKind::Destructive);
}

void TestClassifier::aLeadingCommentDoesNotHideTheVerb() {
    QCOMPARE(classify(QStringLiteral("-- harmless, honestly\nDROP TABLE t")).kind,
             StatementKind::Destructive);
    QCOMPARE(classify(QStringLiteral("/* nested /* comment */ */ TRUNCATE t")).kind,
             StatementKind::Destructive);
    QCOMPARE(classify(QStringLiteral("/* SELECT */ DELETE FROM t")).kind, StatementKind::Write);
}

void TestClassifier::aLeadingCteDoesNotHideTheVerb() {
    // The one every naive classifier gets wrong: the statement starts with
    // WITH and deletes a table.
    const auto deleting =
        classify(QStringLiteral("WITH doomed AS (SELECT id FROM t WHERE n > 5)\n"
                                "DELETE FROM t WHERE id IN (SELECT id FROM doomed)"));
    QCOMPARE(deleting.kind, StatementKind::Write);
    QCOMPARE(deleting.verb.toUpper(), QStringLiteral("DELETE"));
    QVERIFY(!deleting.unqualifiedWrite);

    QCOMPARE(classify(QStringLiteral("WITH x AS (SELECT 1) SELECT * FROM x")).kind,
             StatementKind::Read);

    // And the WHERE check still runs on the verb the CTE was hiding, so a
    // delete-everything behind a CTE is still called out as one.
    const auto everything =
        classify(QStringLiteral("WITH doomed AS (SELECT id FROM t WHERE n > 5) DELETE FROM t"));
    QCOMPARE(everything.kind, StatementKind::Write);
    QVERIFY2(everything.unqualifiedWrite, "the CTE's WHERE does not qualify the delete");
    QCOMPARE(
        classify(QStringLiteral("WITH RECURSIVE x AS (SELECT 1) INSERT INTO t SELECT * FROM x"))
            .kind,
        StatementKind::Write);
}

void TestClassifier::aVerbInsideAStringIsNotTheStatementsVerb() {
    QCOMPARE(classify(QStringLiteral("SELECT 'DROP TABLE t'")).kind, StatementKind::Read);
    QCOMPARE(classify(QStringLiteral("SELECT E'it\\'s DROP'")).kind, StatementKind::Read);
    QCOMPARE(classify(QStringLiteral("SELECT \"DROP TABLE\" FROM t")).kind, StatementKind::Read);
}

void TestClassifier::aDollarQuotedBodyIsNotScannedForVerbs() {
    // The body of a function is not the statement's verb; CREATE FUNCTION is.
    const auto function = classify(QStringLiteral(
        "CREATE FUNCTION f() RETURNS void AS $body$ DELETE FROM t; $body$ LANGUAGE sql"));
    QCOMPARE(function.kind, StatementKind::Structure);
}

void TestClassifier::explainIsAReadButExplainAnalyzeIsNot() {
    // EXPLAIN plans. EXPLAIN ANALYZE runs. This is the difference between a
    // harmless keystroke and an emptied table.
    const auto planned = classify(QStringLiteral("EXPLAIN DELETE FROM t"));
    QCOMPARE(planned.kind, StatementKind::Read);
    QVERIFY(!planned.changesAnything());
    QVERIFY(!planned.executesDespiteExplain);

    for (const QString& sql : {QStringLiteral("EXPLAIN ANALYZE DELETE FROM t"),
                               QStringLiteral("EXPLAIN (ANALYZE, BUFFERS) DELETE FROM t"),
                               QStringLiteral("EXPLAIN ANALYSE DELETE FROM t")}) {
        const auto ran = classify(sql);
        QVERIFY2(ran.changesAnything(), qPrintable(sql));
        QVERIFY2(ran.executesDespiteExplain, qPrintable(sql));
        QCOMPARE(ran.kind, StatementKind::Write);
        // The inner statement is the one that runs, so its missing WHERE is
        // just as missing as it would be without the EXPLAIN in front.
        QVERIFY2(ran.unqualifiedWrite, qPrintable(sql));
    }
    QVERIFY(
        !classify(QStringLiteral("EXPLAIN ANALYZE DELETE FROM t WHERE id = 1")).unqualifiedWrite);

    // And an EXPLAIN ANALYZE of a read is still just a read.
    const auto harmless = classify(QStringLiteral("EXPLAIN ANALYZE SELECT 1"));
    QVERIFY(!harmless.changesAnything());
    QVERIFY(!harmless.executesDespiteExplain);
}

void TestClassifier::copyWritesOnlyWhenItReadsFromSomewhere() {
    QCOMPARE(classify(QStringLiteral("COPY t TO STDOUT")).kind, StatementKind::Read);
    QCOMPARE(classify(QStringLiteral("COPY t FROM STDIN")).kind, StatementKind::Write);
    QCOMPARE(classify(QStringLiteral("COPY (SELECT * FROM t) TO STDOUT")).kind,
             StatementKind::Read);
}

void TestClassifier::updatesAndDeletesWithoutAWhereAreCalledOut() {
    QVERIFY(classify(QStringLiteral("DELETE FROM t")).unqualifiedWrite);
    QVERIFY(classify(QStringLiteral("UPDATE t SET n = 1")).unqualifiedWrite);

    QVERIFY(!classify(QStringLiteral("DELETE FROM t WHERE id = 1")).unqualifiedWrite);
    QVERIFY(!classify(QStringLiteral("UPDATE t SET n = 1 WHERE id = 1")).unqualifiedWrite);

    // An INSERT has nothing to qualify, so it is never "unqualified".
    QVERIFY(!classify(QStringLiteral("INSERT INTO t VALUES (1)")).unqualifiedWrite);
    // Neither is a DROP: it is already as destructive as it gets.
    QVERIFY(!classify(QStringLiteral("DROP TABLE t")).unqualifiedWrite);
}

void TestClassifier::aWhereInsideASubqueryDoesNotQualifyTheDelete() {
    // This deletes every row. The only WHERE in it belongs to the subquery.
    const auto everything =
        classify(QStringLiteral("DELETE FROM t USING (SELECT id FROM u WHERE n > 1) s"));
    QCOMPARE(everything.kind, StatementKind::Write);
    QVERIFY2(everything.unqualifiedWrite, "a WHERE in a subquery does not qualify the delete");

    // And a WHERE in a comment is not a WHERE.
    QVERIFY(classify(QStringLiteral("DELETE FROM t -- WHERE id = 1")).unqualifiedWrite);
    QVERIFY(classify(QStringLiteral("DELETE FROM t /* WHERE id = 1 */")).unqualifiedWrite);
}

void TestClassifier::sessionStatementsChangeNothing() {
    for (const QString& sql : {QStringLiteral("BEGIN"),
                               QStringLiteral("COMMIT"),
                               QStringLiteral("ROLLBACK"),
                               QStringLiteral("SET search_path = app"),
                               QStringLiteral("SAVEPOINT s1")}) {
        const auto classification = classify(sql);
        QCOMPARE(classification.kind, StatementKind::Session);
        QVERIFY2(!classification.changesAnything(), qPrintable(sql));
    }
}

void TestClassifier::anUnrecognisedStatementFailsClosed() {
    // The rule that makes this worth having: what the classifier cannot read,
    // it treats as dangerous. A guess that fails open is not a safety feature.
    const auto unknown = classify(QStringLiteral("FROBNICATE THE WIDGETS"));
    QCOMPARE(unknown.kind, StatementKind::Unknown);
    QVERIFY(unknown.changesAnything());

    // Including a WITH whose body never reaches a verb we know.
    const auto strange = classify(QStringLiteral("WITH x AS (SELECT 1) FROBNICATE x"));
    QCOMPARE(strange.kind, StatementKind::Unknown);
    QVERIFY(strange.changesAnything());
}

void TestClassifier::aWriteHiddenInsideAnotherStatementIsStillOne_data() {
    QTest::addColumn<QString>("sql");
    const auto row = [](const char* sql) { QTest::newRow(sql) << QString::fromUtf8(sql); };

    row("WITH d AS (DELETE FROM t WHERE id = 1 RETURNING *) SELECT * FROM d");
    row("WITH a AS (SELECT 1), d AS MATERIALIZED (INSERT INTO t VALUES (1)) SELECT 1");
    row("WITH a AS (WITH b AS (SELECT 1) UPDATE t SET n = 1 WHERE id = 2) TABLE a");
    row("WITH m AS (MERGE INTO t USING u ON t.id = u.id WHEN MATCHED THEN DELETE) SELECT 1");
    row("WITH values AS (SELECT 1) DELETE FROM t WHERE id = 1");
    row("WITH RECURSIVE a AS (SELECT 1) SEARCH DEPTH FIRST BY n SET o DELETE FROM t WHERE id = 1");
    row("(WITH d AS (DELETE FROM t WHERE id = 1 RETURNING *) SELECT * FROM d)");
    row("WITH a AS (SELECT 1) SELECT * INTO copied FROM a");

    row("COPY (DELETE FROM t WHERE id = 1 RETURNING *) TO STDOUT");
    row("COPY (WITH d AS (DELETE FROM t WHERE id = 1 RETURNING *) SELECT 1) TO STDOUT");
    row("COPY t TO PROGRAM 'cat'");
    row("COPY (SELECT 1) TO PROGRAM 'cat'");
    row("COPY t (a, b) FROM PROGRAM 'cat'");

    row("SELECT * INTO copied FROM t");
    row("(SELECT 1 INTO copied)");
    row("SELECT 1 -- note\r INTO copied");
}

void TestClassifier::aWriteHiddenInsideAnotherStatementIsStillOne() {
    QFETCH(const QString, sql);
    const auto plain = classify(sql);
    QCOMPARE(plain.kind, StatementKind::Write);
    QVERIFY(plain.changesAnything());

    if (sql.startsWith(QStringLiteral("COPY"))) {
        return; // not something EXPLAIN takes
    }
    // Options in parentheses, and possibly the statement too.
    for (const char* prefix : {"EXPLAIN ANALYZE ", "EXPLAIN (ANALYZE, FORMAT JSON) "}) {
        const auto analyzed = classify(QString::fromUtf8(prefix) + sql);
        QCOMPARE(analyzed.kind, StatementKind::Write);
        QVERIFY(analyzed.executesDespiteExplain);
    }
    const auto planned = classify(QStringLiteral("EXPLAIN ") + sql);
    QVERIFY(!planned.changesAnything());
    QVERIFY(!planned.unqualifiedWrite);
}

void TestClassifier::aWordThatOnlyLooksLikeAWriteIsNotOne_data() {
    QTest::addColumn<QString>("sql");
    const auto row = [](const char* sql) { QTest::newRow(sql) << QString::fromUtf8(sql); };

    row("SELECT * FROM t FOR UPDATE");
    row("WITH a AS (SELECT * FROM t FOR UPDATE) SELECT * FROM a");
    row("WITH a AS (SELECT * FROM t FOR NO KEY UPDATE) SELECT * FROM a");
    row("WITH a AS (SELECT t.delete, \"insert\" FROM t) SELECT 'DELETE FROM t' FROM a");
    row("WITH a AS (SELECT 1 /* DELETE FROM t */) SELECT * FROM a -- INTO b");
    row("(WITH a AS (SELECT 1) SELECT * FROM a)");
    row("SELECT 'x' AS \"into\"");
    row("COPY (SELECT * FROM t) TO STDOUT");
    row("COPY program TO STDOUT");
}

void TestClassifier::aWordThatOnlyLooksLikeAWriteIsNotOne() {
    // Confirmations are worth something only while they are rare.
    QFETCH(const QString, sql);
    QCOMPARE(classify(sql).kind, StatementKind::Read);
}

void TestClassifier::anInnerDeleteWithoutAWhereIsCalledOut() {
    // The WHERE belongs to the SELECT. The delete takes every row.
    const auto every = classify(
        QStringLiteral("WITH d AS (DELETE FROM t RETURNING *) SELECT * FROM d WHERE id = 1"));
    QVERIFY(every.unqualifiedWrite);
    QCOMPARE(every.verb, QStringLiteral("DELETE"));

    QVERIFY(!classify(QStringLiteral("WITH a AS (SELECT 1) INSERT INTO t SELECT 1 "
                                     "ON CONFLICT (id) DO UPDATE SET n = 1"))
                 .unqualifiedWrite);
}

void TestClassifier::anEmptyStatementIsHarmless() {
    QVERIFY(!classify(QString()).changesAnything());
    QVERIFY(!classify(QStringLiteral("   \n  ")).changesAnything());
    QVERIFY(!classify(QStringLiteral("-- just a comment")).changesAnything());
}

QTEST_GUILESS_MAIN(TestClassifier)
#include "tst_classifier.moc"
