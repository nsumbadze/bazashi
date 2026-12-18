// SPDX-License-Identifier: GPL-3.0-or-later
#include <QTest>

#include "core/sql/ResultTitle.h"

using bazashi::core::sql::kResultTitleMaxLength;
using bazashi::core::sql::kResultTitleWordsLength;
using bazashi::core::sql::resultTitle;

class TestResultTitle : public QObject {
    Q_OBJECT

private slots:
    void namesWhatTheQueryReads_data();
    void namesWhatTheQueryReads();
    void withoutARelationTheOpeningWordsAreTheTitle_data();
    void withoutARelationTheOpeningWordsAreTheTitle();
    void longOpeningWordsAreCutWithAnEllipsis();
    void aLongNameIsCutWithAnEllipsis();
    void aTitleIsNeverEmpty_data();
    void aTitleIsNeverEmpty();
    void textThatIsNotSqlEndsRatherThanHangs();
};

void TestResultTitle::namesWhatTheQueryReads_data() {
    QTest::addColumn<QString>("sql");
    QTest::addColumn<QString>("title");

    // One relation: its name, the schema dropped, quotes removed.
    QTest::newRow("table") << QStringLiteral("select * from changes") << QStringLiteral("changes");
    QTest::newRow("schema") << QStringLiteral("select * from card_corner.changes")
                            << QStringLiteral("changes");
    QTest::newRow("upper case") << QStringLiteral("SELECT id FROM App.Customer WHERE id = 1")
                                << QStringLiteral("Customer");
    QTest::newRow("quoted") << QStringLiteral("select * from \"Odd Name\"")
                            << QStringLiteral("Odd Name");
    QTest::newRow("quoted with schema")
        << QStringLiteral("select * from \"My Schema\".\"Odd \"\"Name\"\"\" o")
        << QStringLiteral("Odd \"Name\"");
    QTest::newRow("quoted schema, plain table")
        << QStringLiteral("select * from \"card.corner\".changes") << QStringLiteral("changes");
    QTest::newRow("alias") << QStringLiteral("select c.* from changes c")
                           << QStringLiteral("changes");
    QTest::newRow("alias with as")
        << QStringLiteral("select * from changes as c (a, b)") << QStringLiteral("changes");
    QTest::newRow("only") << QStringLiteral("select * from only card_corner.changes")
                          << QStringLiteral("changes");
    QTest::newRow("inheritance star")
        << QStringLiteral("select * from changes * where true") << QStringLiteral("changes");
    QTest::newRow("tablesample") << QStringLiteral(
                                        "select * from changes tablesample bernoulli (10)")
                                 << QStringLiteral("changes");
    QTest::newRow("clauses after from")
        << QStringLiteral("select a, count(*) from changes where b > 1 group by a "
                          "having count(*) > 2 order by a limit 5 offset 1")
        << QStringLiteral("changes");
    QTest::newRow("for update") << QStringLiteral("select * from changes for update")
                                << QStringLiteral("changes");
    QTest::newRow("select into") << QStringLiteral("select * into archive from changes")
                                 << QStringLiteral("changes");
    QTest::newRow("empty select list")
        << QStringLiteral("select from changes") << QStringLiteral("changes");

    // Joins and comma lists, in the order written.
    QTest::newRow("join")
        << QStringLiteral(
               "select * from card_corner.changes c join activity_run a on a.id = c.run_id")
        << QStringLiteral("changes + activity_run");
    QTest::newRow("join on parentheses")
        << QStringLiteral("select * from changes c join activity_run a on (a.id = c.run_id "
                          "and a.kind in (select kind from kinds))")
        << QStringLiteral("changes + activity_run");
    QTest::newRow("join using") << QStringLiteral("select * from a join b using (id)")
                                << QStringLiteral("a + b");
    QTest::newRow("left outer join")
        << QStringLiteral("select * from a left outer join b on true") << QStringLiteral("a + b");
    QTest::newRow("natural join") << QStringLiteral("select * from a natural join b")
                                  << QStringLiteral("a + b");
    QTest::newRow("cross join") << QStringLiteral("select * from a cross join b")
                                << QStringLiteral("a + b");
    QTest::newRow("comma") << QStringLiteral("select * from changes, activity_run")
                           << QStringLiteral("changes + activity_run");
    QTest::newRow("three") << QStringLiteral("select * from changes c, activity_run a, users u")
                           << QStringLiteral("changes + 2 more");
    QTest::newRow("three joined") << QStringLiteral(
                                         "select * from changes c join activity_run a on true "
                                         "left join users u on u.id = c.user_id")
                                  << QStringLiteral("changes + 2 more");
    QTest::newRow("bracketed join")
        << QStringLiteral("select * from (a join b on a.id = b.id) join c on true")
        << QStringLiteral("a + 2 more");
    QTest::newRow("nested bracketed join")
        << QStringLiteral("select * from ((a join b on true) join c on true)")
        << QStringLiteral("a + 2 more");
    QTest::newRow("bracketed subquery")
        << QStringLiteral("select * from ((select * from a)) s") << QStringLiteral("a");
    QTest::newRow("self join, named once")
        << QStringLiteral("select * from changes a join changes b on a.parent = b.id")
        << QStringLiteral("changes");

    // Functions.
    QTest::newRow("function") << QStringLiteral("select * from generate_series(1, 10) g")
                              << QStringLiteral("generate_series");
    QTest::newRow("function with schema")
        << QStringLiteral("select * from pg_catalog.generate_series(1, 10)")
        << QStringLiteral("generate_series");
    QTest::newRow("function with ordinality")
        << QStringLiteral("select * from unnest(array[1,2]) with ordinality as u(x, n)")
        << QStringLiteral("unnest");
    QTest::newRow("rows from")
        << QStringLiteral("select * from rows from (generate_series(1, 3), unnest(array[1]))")
        << QStringLiteral("generate_series + unnest");
    QTest::newRow("a table called rows")
        << QStringLiteral("select * from rows r") << QStringLiteral("rows");

    // LATERAL.
    QTest::newRow("lateral subquery")
        << QStringLiteral("select * from changes c, lateral (select * from activity_run a "
                          "where a.id = c.run_id limit 1) last")
        << QStringLiteral("changes + activity_run");
    QTest::newRow("lateral join")
        << QStringLiteral("select * from changes c cross join lateral unnest(c.tags) t")
        << QStringLiteral("changes + unnest");

    // Subqueries in FROM take the title of their own FROM.
    QTest::newRow("subquery") << QStringLiteral("select * from (select * from changes) s")
                              << QStringLiteral("changes");
    QTest::newRow("nested subquery")
        << QStringLiteral("select * from (select * from (select id from changes) a) b")
        << QStringLiteral("changes");
    QTest::newRow("subquery join")
        << QStringLiteral("select * from (select * from a join b on true) s")
        << QStringLiteral("a + b");
    QTest::newRow("subquery without from beside a table")
        << QStringLiteral("select * from (select 1 as id) s join changes c using (id)")
        << QStringLiteral("changes");
    QTest::newRow("subquery with union")
        << QStringLiteral("select * from (select id from a union all select id from b) u")
        << QStringLiteral("a + b");

    // FROM elsewhere is not the statement's FROM.
    QTest::newRow("from in a select-list subquery")
        << QStringLiteral("select (select count(*) from activity_run) as n from changes")
        << QStringLiteral("changes");
    QTest::newRow("from in a function")
        << QStringLiteral("select extract(year from created), substring(name from 2) "
                          "from changes")
        << QStringLiteral("changes");
    QTest::newRow("is distinct from")
        << QStringLiteral("select a is distinct from b, a is not distinct from b from changes")
        << QStringLiteral("changes");
    QTest::newRow("from in where")
        << QStringLiteral("select * from changes where id in (select id from activity_run) "
                          "and a is distinct from b")
        << QStringLiteral("changes");

    // Keywords that are not keywords.
    QTest::newRow("from in a string")
        << QStringLiteral("select 'from nowhere' as a from changes") << QStringLiteral("changes");
    QTest::newRow("from in an E-string")
        << QStringLiteral("select E'it\\'s from x' from changes") << QStringLiteral("changes");
    QTest::newRow("from in dollar quotes")
        << QStringLiteral("select $q$ from x $q$ from changes") << QStringLiteral("changes");
    QTest::newRow("from in a line comment")
        << QStringLiteral("select 1 -- from nowhere\nfrom changes") << QStringLiteral("changes");
    QTest::newRow("from in a nested comment")
        << QStringLiteral("select /* from a /* from b */ from c */ * from changes")
        << QStringLiteral("changes");
    QTest::newRow("leading comment")
        << QStringLiteral("-- the list\n/* of changes */ select * from changes")
        << QStringLiteral("changes");
    QTest::newRow("trailing comment")
        << QStringLiteral("select * from changes -- every one of them")
        << QStringLiteral("changes");
    QTest::newRow("trailing block comment")
        << QStringLiteral("select * from changes /* join users */") << QStringLiteral("changes");
    QTest::newRow("trailing semicolon")
        << QStringLiteral("select * from changes;") << QStringLiteral("changes");

    // Set operations read every branch.
    QTest::newRow("union") << QStringLiteral("select id from a union all select id from b")
                           << QStringLiteral("a + b");
    QTest::newRow("union of one table")
        << QStringLiteral("select id from a where x union select id from a where y")
        << QStringLiteral("a");
    QTest::newRow("bracketed branches")
        << QStringLiteral("(select id from a) except (select id from b)")
        << QStringLiteral("a + b");

    // WITH: the final statement's FROM, even when it names a CTE.
    QTest::newRow("with")
        << QStringLiteral(
               "with recent as (select * from changes where at > now()) select * from recent")
        << QStringLiteral("recent");
    QTest::newRow("with recursive")
        << QStringLiteral("WITH RECURSIVE t(n) AS (VALUES (1) UNION ALL SELECT n+1 FROM t "
                          "WHERE n < 5), u AS MATERIALIZED (SELECT 1) SELECT * FROM t, u")
        << QStringLiteral("t + u");
    QTest::newRow("data-modifying with")
        << QStringLiteral("with d as (delete from changes returning *) select * from d")
        << QStringLiteral("d");
    QTest::newRow("with then insert")
        << QStringLiteral("with x as (select 1) insert into archive select * from x")
        << QStringLiteral("archive");

    // Writes name their target.
    QTest::newRow("insert")
        << QStringLiteral("insert into card_corner.changes (a, b) values (1, 2) returning *")
        << QStringLiteral("changes");
    QTest::newRow("insert select")
        << QStringLiteral("insert into archive select * from changes returning id")
        << QStringLiteral("archive");
    QTest::newRow("update")
        << QStringLiteral(
               "update only changes c set a = 1 from users u where u.id = c.uid returning *")
        << QStringLiteral("changes");
    QTest::newRow("delete") << QStringLiteral(
                                   "delete from \"Odd Name\" using users where true returning *")
                            << QStringLiteral("Odd Name");
    QTest::newRow("merge") << QStringLiteral("merge into changes c using incoming i on c.id = i.id "
                                             "when matched then update set a = i.a returning *")
                           << QStringLiteral("changes");

    // TABLE is a relation, said briefly.
    QTest::newRow("table command") << QStringLiteral("table t") << QStringLiteral("t");
    QTest::newRow("table command, schema")
        << QStringLiteral("TABLE ONLY app.customer") << QStringLiteral("customer");
}

void TestResultTitle::namesWhatTheQueryReads() {
    QFETCH(QString, sql);
    QFETCH(QString, title);
    QCOMPARE(resultTitle(sql), title);
}

void TestResultTitle::withoutARelationTheOpeningWordsAreTheTitle_data() {
    QTest::addColumn<QString>("sql");
    QTest::addColumn<QString>("title");

    QTest::newRow("select 1") << QStringLiteral("select 1") << QStringLiteral("select 1");
    QTest::newRow("whitespace collapsed")
        << QStringLiteral("SELECT\n\t111   AS a") << QStringLiteral("SELECT 111 AS a");
    QTest::newRow("values") << QStringLiteral("values (1), (2)")
                            << QStringLiteral("values (1), (2)");
    QTest::newRow("show") << QStringLiteral("show search_path")
                          << QStringLiteral("show search_path");
    QTest::newRow("comments dropped")
        << QStringLiteral("-- first\nselect /* the answer */ 42 -- done")
        << QStringLiteral("select 42");
    QTest::newRow("from only in a comment")
        << QStringLiteral("select 1 /* from changes */") << QStringLiteral("select 1");
    QTest::newRow("from only in a string")
        << QStringLiteral("select 'from changes'") << QStringLiteral("select 'from changes'");
    QTest::newRow("from only in a select-list subquery")
        << QStringLiteral("select (select 1 from x)") << QStringLiteral("select (select 1 from x)");
    QTest::newRow("subquery without a from") << QStringLiteral("select * from (select 1) s")
                                             << QStringLiteral("select * from (select 1\u2026");
    QTest::newRow("cte without a from") << QStringLiteral("with x as (select 1) select 2")
                                        << QStringLiteral("with x as (select 1) se\u2026");
    QTest::newRow("explain") << QStringLiteral("explain select * from t")
                             << QStringLiteral("explain select * from t");
}

void TestResultTitle::withoutARelationTheOpeningWordsAreTheTitle() {
    QFETCH(QString, sql);
    QFETCH(QString, title);
    QCOMPARE(resultTitle(sql), title);
    QVERIFY(resultTitle(sql).size() <= kResultTitleWordsLength);
}

void TestResultTitle::longOpeningWordsAreCutWithAnEllipsis() {
    const QString title =
        resultTitle(QStringLiteral("select   1 as one,\n  2 as two,\n  3 as three, 4 as four"));
    QCOMPARE(title, QStringLiteral("select 1 as one, 2 as t\u2026"));
    QCOMPARE(title.size(), kResultTitleWordsLength);

    // Not cut in the middle of a surrogate pair.
    const QString emoji = QStringLiteral("select '12345678901234\U0001F600'");
    const QString cut = resultTitle(emoji);
    QVERIFY(cut.size() <= kResultTitleWordsLength);
    QVERIFY(!cut.at(cut.size() - 2).isHighSurrogate());

    // A string that spans lines reads as one line.
    QCOMPARE(resultTitle(QStringLiteral("select 'a\n\nb'")), QStringLiteral("select 'a b'"));
}

void TestResultTitle::aLongNameIsCutWithAnEllipsis() {
    const QString name(60, QLatin1Char('x'));
    const QString title = resultTitle(QStringLiteral("select * from s.") + name);
    QCOMPARE(title.size(), kResultTitleMaxLength);
    QVERIFY(title.endsWith(QChar(0x2026)));
    QVERIFY(title.startsWith(QStringLiteral("xxxx")));

    const QString joined =
        resultTitle(QStringLiteral("select * from ") + name + QStringLiteral(" join b on true"));
    QCOMPARE(joined.size(), kResultTitleMaxLength);

    // A quoted name holding a line break still makes a one-line title.
    QCOMPARE(resultTitle(QStringLiteral("select * from \"two\nlines\"")),
             QStringLiteral("two lines"));
}

void TestResultTitle::aTitleIsNeverEmpty_data() {
    QTest::addColumn<QString>("sql");
    QTest::newRow("empty") << QString();
    QTest::newRow("blank") << QStringLiteral("  \n\t ");
    QTest::newRow("comment only") << QStringLiteral("-- nothing here");
    QTest::newRow("block comment only") << QStringLiteral("/* nothing /* here */ */");
    QTest::newRow("from nothing") << QStringLiteral("select * from");
    QTest::newRow("empty quoted name") << QStringLiteral("select * from \"\"");
    QTest::newRow("unterminated quote") << QStringLiteral("select * from \"open");
    QTest::newRow("semicolon") << QStringLiteral(";");
}

void TestResultTitle::aTitleIsNeverEmpty() {
    QFETCH(QString, sql);
    const QString title = resultTitle(sql);
    QVERIFY2(!title.trimmed().isEmpty(), qPrintable(sql));
    QVERIFY(title.size() <= kResultTitleMaxLength);
}

void TestResultTitle::textThatIsNotSqlEndsRatherThanHangs() {
    // Unbalanced brackets, stray punctuation, unterminated everything: the
    // reader must finish and return something.
    const QStringList garbage = {
        QStringLiteral("select * from ((((a"),
        QStringLiteral("select * from a))))) join b"),
        QStringLiteral("select * from a join join join"),
        QStringLiteral("select * from , , ,"),
        QStringLiteral("select * from rows from (,,)"),
        QStringLiteral("select * from rows from"),
        QStringLiteral("with with with"),
        QStringLiteral("select * from a union union"),
        QStringLiteral("select * from $$ unterminated"),
        QStringLiteral("select * from /* unterminated"),
        QStringLiteral("insert into"),
        QStringLiteral("select * from a."),
        QStringLiteral(")))((("),
    };
    for (const QString& sql : garbage) {
        QVERIFY2(!resultTitle(sql).isEmpty(), qPrintable(sql));
    }
    QCOMPARE(resultTitle(QStringLiteral("select * from ((((a")), QStringLiteral("a"));
    QCOMPARE(resultTitle(QStringLiteral("select * from a.")), QStringLiteral("a"));
}

QTEST_GUILESS_MAIN(TestResultTitle)
#include "tst_resulttitle.moc"
