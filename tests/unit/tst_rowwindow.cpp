// SPDX-License-Identifier: GPL-3.0-or-later
#include <QTest>

#include "core/sql/RowWindow.h"

using bazashi::core::sql::isPageable;
using bazashi::core::sql::RowWindow;
using bazashi::core::sql::withRowWindow;

class TestRowWindow : public QObject {
    Q_OBJECT

private slots:
    void plainReadsArePageable_data();
    void plainReadsArePageable();
    void statementsThatMustRunAsWrittenAreNot_data();
    void statementsThatMustRunAsWrittenAreNot();
    void theWindowIsAppendedOnLinesOfItsOwn();
    void theFirstPageOfEverythingChangesNothing();
};

void TestRowWindow::plainReadsArePageable_data() {
    QTest::addColumn<QString>("sql");
    QTest::newRow("select") << QStringLiteral("select * from card_corner.changes");
    QTest::newRow("upper case") << QStringLiteral("SELECT id FROM t WHERE x = 1 ORDER BY id");
    QTest::newRow("union") << QStringLiteral("select 1 union all select 2");
    QTest::newRow("values") << QStringLiteral("values (1), (2)");
    QTest::newRow("table") << QStringLiteral("table app.customer");
    QTest::newRow("cte") << QStringLiteral("with x as (select 1 as a) select * from x");
    // A LIMIT inside parentheses belongs to the subquery, not the statement.
    QTest::newRow("subquery limit")
        << QStringLiteral("select * from (select * from t limit 5) s where s.id > 1");
    QTest::newRow("keyword in a string") << QStringLiteral("select 'limit 3' as note");
    QTest::newRow("keyword in an identifier") << QStringLiteral("select \"limit\" from t");
    QTest::newRow("keyword in a comment") << QStringLiteral("select 1 /* for update */");
    QTest::newRow("keyword in dollar quotes") << QStringLiteral("select $$ offset 4 $$");
    QTest::newRow("leading comment") << QStringLiteral("-- the list\nselect 1");
}

void TestRowWindow::plainReadsArePageable() {
    QFETCH(QString, sql);
    QVERIFY2(isPageable(sql), qPrintable(sql));
}

void TestRowWindow::statementsThatMustRunAsWrittenAreNot_data() {
    QTest::addColumn<QString>("sql");
    QTest::newRow("own limit") << QStringLiteral("select * from t limit 10");
    QTest::newRow("own offset") << QStringLiteral("select * from t offset 10");
    QTest::newRow("own fetch") << QStringLiteral("select * from t fetch first 3 rows only");
    QTest::newRow("for update") << QStringLiteral("select * from t for update");
    QTest::newRow("select into") << QStringLiteral("select * into new_table from t");
    QTest::newRow("insert") << QStringLiteral("insert into t values (1)");
    QTest::newRow("update returning") << QStringLiteral("update t set a = 1 returning *");
    QTest::newRow("delete") << QStringLiteral("delete from t");
    // A SELECT on the outside that deletes on the inside: another page would
    // run the delete again.
    QTest::newRow("data-modifying cte")
        << QStringLiteral("with d as (delete from t returning *) select * from d");
    QTest::newRow("show") << QStringLiteral("show search_path");
    QTest::newRow("explain") << QStringLiteral("explain select 1");
    QTest::newRow("parenthesised") << QStringLiteral("(select 1)");
    QTest::newRow("empty") << QString();
}

void TestRowWindow::statementsThatMustRunAsWrittenAreNot() {
    QFETCH(QString, sql);
    QVERIFY2(!isPageable(sql), qPrintable(sql));
    QVERIFY(!withRowWindow(sql, RowWindow{.offset = 0, .limit = 500}).has_value());
}

void TestRowWindow::theWindowIsAppendedOnLinesOfItsOwn() {
    // On a line of its own, so a trailing comment does not swallow it.
    QCOMPARE(
        withRowWindow(QStringLiteral("select 1 -- note"), RowWindow{.offset = 0, .limit = 500}),
        std::optional<QString>(QStringLiteral("select 1 -- note\nLIMIT 500")));
    QCOMPARE(withRowWindow(QStringLiteral("select 1"), RowWindow{.offset = 1000, .limit = 500}),
             std::optional<QString>(QStringLiteral("select 1\nLIMIT 500\nOFFSET 1000")));
    // All of it from a later row: an offset alone.
    QCOMPARE(withRowWindow(QStringLiteral("select 1"), RowWindow{.offset = 20, .limit = 0}),
             std::optional<QString>(QStringLiteral("select 1\nOFFSET 20")));
}

void TestRowWindow::theFirstPageOfEverythingChangesNothing() {
    QVERIFY(!withRowWindow(QStringLiteral("select 1"), RowWindow{}).has_value());
}

QTEST_GUILESS_MAIN(TestRowWindow)
#include "tst_rowwindow.moc"
