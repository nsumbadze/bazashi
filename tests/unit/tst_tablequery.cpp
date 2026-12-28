// SPDX-License-Identifier: GPL-3.0-or-later
//
// Composing a browse query. Two properties matter more than the rest: an
// identifier the user did not choose (a column called `order`, a table called
// `Mixed Case Table`) must still work, and a *value* the user typed must never
// be able to change what the statement does.

#include <QTest>

#include "core/sql/Splitter.h"
#include "db/pg/PgTableQuery.h"
#include "support/TestSupport.h"

using namespace bazashi::db;
using bazashi::db::pg::countRows;
using bazashi::db::pg::selectPage;

namespace {

TableQuery customers() {
    TableQuery query;
    query.schema = QStringLiteral("app");
    query.relation = QStringLiteral("customer");
    return query;
}

QString parameterAt(const BoundStatement& statement, int index) {
    const auto& value = statement.parameters.at(index);
    return value.has_value() ? QString::fromUtf8(*value) : QString();
}

} // namespace

class TestTableQuery : public QObject {
    Q_OBJECT

private slots:
    void init();

    void anEmptyQueryProducesNothing();
    void aPlainPageSelectsEverythingWithABound();
    void identifiersAreQuoted();
    void filterValuesAreBoundNeverInterpolated();
    void aValueThatLooksLikeSqlIsStillJustAValue();
    void operatorsThatTakeNoValueBindNothing();
    void wildcardsBelongToTheValueNotTheUser();
    void orderingComparisonsUseTheColumnsOwnOrderNotTextOrder();
    void sortingIsAppliedInTheOrderGiven();
    void limitAndOffsetAreClamped();
    void theCountIgnoresSortingAndPagingButKeepsFilters();
    void filtersWithNoColumnAreSkipped();
    void aValueListIsSplitOnCommasAndRespectsQuotes();
    void oneOfBindsEveryElementSeparately();
    void anEmptyValueListIsNoFilterRatherThanASyntaxError();
};

void TestTableQuery::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestTableQuery::anEmptyQueryProducesNothing() {
    QVERIFY(selectPage(TableQuery{}).sql.isEmpty());
    QVERIFY(countRows(TableQuery{}).sql.isEmpty());

    TableQuery halfway;
    halfway.schema = QStringLiteral("app");
    QVERIFY(selectPage(halfway).sql.isEmpty());
}

void TestTableQuery::aPlainPageSelectsEverythingWithABound() {
    const BoundStatement statement = selectPage(customers());
    QVERIFY(statement.sql.contains(QStringLiteral("SELECT *")));
    QVERIFY(statement.sql.contains(QStringLiteral("\"app\".\"customer\"")));
    // Bounded even with no paging asked for: a browse view that fetches a
    // whole table on open hangs on the first large one somebody clicks.
    QVERIFY(statement.sql.contains(QStringLiteral("LIMIT 200")));
    QVERIFY(statement.sql.contains(QStringLiteral("OFFSET 0")));
    QVERIFY(statement.parameters.isEmpty());
    QVERIFY(!statement.sql.contains(QStringLiteral("WHERE")));
}

void TestTableQuery::identifiersAreQuoted() {
    // Both of these are in the test database, and both are unquotable by
    // accident: `order` is a reserved word and `Mixed Case Table` is not
    // lower case.
    TableQuery query;
    query.schema = QStringLiteral("app");
    query.relation = QStringLiteral("Mixed Case Table");
    query.sort.append(
        ColumnSort{.column = QStringLiteral("order"), .direction = SortDirection::Descending});
    query.filters.append(ColumnFilter{
        .column = QStringLiteral("Odd Column"), .op = FilterOperator::IsNull, .value = {}});

    const BoundStatement statement = selectPage(query);
    QVERIFY(statement.sql.contains(QStringLiteral("\"app\".\"Mixed Case Table\"")));
    QVERIFY(statement.sql.contains(QStringLiteral("\"order\" DESC")));
    QVERIFY(statement.sql.contains(QStringLiteral("\"Odd Column\" IS NULL")));
}

void TestTableQuery::filterValuesAreBoundNeverInterpolated() {
    TableQuery query = customers();
    query.filters.append(ColumnFilter{.column = QStringLiteral("email"),
                                      .op = FilterOperator::Equals,
                                      .value = QStringLiteral("a@example.com")});

    const BoundStatement statement = selectPage(query);
    QVERIFY2(!statement.sql.contains(QStringLiteral("a@example.com")), qPrintable(statement.sql));
    QVERIFY(statement.sql.contains(QStringLiteral("$1")));
    QCOMPARE(statement.parameters.size(), 1);
    QCOMPARE(parameterAt(statement, 0), QStringLiteral("a@example.com"));
}

void TestTableQuery::aValueThatLooksLikeSqlIsStillJustAValue() {
    // The whole reason for binding. None of this reaches the parser, so none
    // of it needs escaping to be right -- and "needs escaping to be right" is
    // the property that eventually goes wrong.
    TableQuery query = customers();
    query.filters.append(ColumnFilter{.column = QStringLiteral("email"),
                                      .op = FilterOperator::Equals,
                                      .value = QStringLiteral("x'; DROP TABLE app.customer; --")});

    const BoundStatement statement = selectPage(query);
    QVERIFY2(!statement.sql.contains(QStringLiteral("DROP")), qPrintable(statement.sql));
    QCOMPARE(statement.parameters.size(), 1);
    QCOMPARE(parameterAt(statement, 0), QStringLiteral("x'; DROP TABLE app.customer; --"));

    // And the statement it produced is still exactly one statement.
    QCOMPARE(bazashi::core::sql::split(statement.sql).size(), size_t{1});
}

void TestTableQuery::operatorsThatTakeNoValueBindNothing() {
    QVERIFY(!takesValue(FilterOperator::IsNull));
    QVERIFY(!takesValue(FilterOperator::IsNotNull));
    QVERIFY(takesValue(FilterOperator::Equals));
    QVERIFY(takesValue(FilterOperator::Contains));

    TableQuery query = customers();
    query.filters.append(ColumnFilter{.column = QStringLiteral("email"),
                                      .op = FilterOperator::IsNotNull,
                                      .value = QStringLiteral("ignored")});

    const BoundStatement statement = selectPage(query);
    QVERIFY(statement.sql.contains(QStringLiteral("IS NOT NULL")));
    QVERIFY2(statement.parameters.isEmpty(), "a value was bound for an operator that has none");
}

void TestTableQuery::wildcardsBelongToTheValueNotTheUser() {
    // Binding stops a value changing the *statement*. It does not stop ILIKE
    // reading `%` and `_` inside that value as pattern characters -- so
    // searching for "50%" would have matched "50" followed by anything.
    TableQuery query = customers();
    query.filters.append(ColumnFilter{.column = QStringLiteral("email"),
                                      .op = FilterOperator::Contains,
                                      .value = QStringLiteral("50%")});

    const BoundStatement statement = selectPage(query);
    QVERIFY(statement.sql.contains(QStringLiteral("ILIKE")));
    QVERIFY2(statement.sql.contains(QStringLiteral("ESCAPE")), qPrintable(statement.sql));
    // The user's % is escaped; only the two this added are wildcards.
    QCOMPARE(parameterAt(statement, 0), QStringLiteral("%50!%%"));

    // Underscore is a single-character wildcard and gets the same treatment;
    // it turns up in column values far more often than a percent sign does.
    TableQuery underscore = customers();
    underscore.filters.append(ColumnFilter{.column = QStringLiteral("email"),
                                           .op = FilterOperator::Contains,
                                           .value = QStringLiteral("a_b")});
    QCOMPARE(parameterAt(selectPage(underscore), 0), QStringLiteral("%a!_b%"));
    // And no backslash in the text: to a server with
    // standard_conforming_strings off it would swallow the closing quote.
    QVERIFY(!selectPage(underscore).sql.contains(QLatin1Char('\\')));

    TableQuery prefix = customers();
    prefix.filters.append(ColumnFilter{.column = QStringLiteral("email"),
                                       .op = FilterOperator::StartsWith,
                                       .value = QStringLiteral("user1")});
    QCOMPARE(parameterAt(selectPage(prefix), 0), QStringLiteral("user1%"));
}

void TestTableQuery::orderingComparisonsUseTheColumnsOwnOrderNotTextOrder() {
    // `"id"::text < '100'` excludes 20 and includes 1000. Equality survives a
    // cast to text and ordering does not, so the four comparison operators
    // leave the column alone and let the server infer the parameter's type
    // from it -- which is the only way `< 100` on an integer column means what
    // the person typing it meant.
    for (const FilterOperator op : {FilterOperator::LessThan,
                                    FilterOperator::LessOrEqual,
                                    FilterOperator::GreaterThan,
                                    FilterOperator::GreaterOrEqual}) {
        TableQuery query = customers();
        query.filters.append(
            ColumnFilter{.column = QStringLiteral("id"), .op = op, .value = QStringLiteral("100")});

        const BoundStatement statement = selectPage(query);
        QVERIFY2(!statement.sql.contains(QStringLiteral("::text")), qPrintable(statement.sql));
        QVERIFY2(statement.sql.contains(QStringLiteral("\"id\"")), qPrintable(statement.sql));
        // Still bound: dropping the cast does not drop the parameter.
        QCOMPARE(statement.parameters.size(), 1);
        QCOMPARE(parameterAt(statement, 0), QStringLiteral("100"));
    }

    // Equality keeps its cast, deliberately: a filter box holds text, and
    // `id = $1` would fail on everything the user has half-typed.
    TableQuery equality = customers();
    equality.filters.append(ColumnFilter{.column = QStringLiteral("id"),
                                         .op = FilterOperator::Equals,
                                         .value = QStringLiteral("100")});
    QVERIFY(selectPage(equality).sql.contains(QStringLiteral("::text")));
}

void TestTableQuery::sortingIsAppliedInTheOrderGiven() {
    TableQuery query = customers();
    query.sort.append(
        ColumnSort{.column = QStringLiteral("created_at"), .direction = SortDirection::Descending});
    query.sort.append(
        ColumnSort{.column = QStringLiteral("id"), .direction = SortDirection::Ascending});

    const QString sql = selectPage(query).sql;
    QVERIFY(sql.contains(QStringLiteral("ORDER BY \"created_at\" DESC, \"id\" ASC")));
}

void TestTableQuery::limitAndOffsetAreClamped() {
    TableQuery query = customers();
    query.limit = 0;
    query.offset = -50;
    const QString sql = selectPage(query).sql;

    // A LIMIT of zero returns a page with nothing on it and looks like a bug;
    // a negative OFFSET is a syntax error.
    QVERIFY2(sql.contains(QStringLiteral("LIMIT 1")), qPrintable(sql));
    QVERIFY2(sql.contains(QStringLiteral("OFFSET 0")), qPrintable(sql));
}

void TestTableQuery::theCountIgnoresSortingAndPagingButKeepsFilters() {
    TableQuery query = customers();
    query.sort.append(ColumnSort{.column = QStringLiteral("id"), .direction = {}});
    query.offset = 400;
    query.filters.append(ColumnFilter{.column = QStringLiteral("email"),
                                      .op = FilterOperator::StartsWith,
                                      .value = QStringLiteral("user1")});

    const BoundStatement statement = countRows(query);
    QVERIFY(statement.sql.contains(QStringLiteral("count(*)")));
    // Sorting a count is work whose result is thrown away; paging it would
    // make the total depend on which page you happen to be looking at.
    QVERIFY2(!statement.sql.contains(QStringLiteral("ORDER BY")), qPrintable(statement.sql));
    QVERIFY2(!statement.sql.contains(QStringLiteral("LIMIT")), qPrintable(statement.sql));
    QVERIFY2(!statement.sql.contains(QStringLiteral("OFFSET")), qPrintable(statement.sql));
    QVERIFY(statement.sql.contains(QStringLiteral("ILIKE")));
    QCOMPARE(statement.parameters.size(), 1);
}

void TestTableQuery::filtersWithNoColumnAreSkipped() {
    // The filter row starts empty. A half-filled row is a row the user is
    // still typing, not a reason to fail.
    TableQuery query = customers();
    query.filters.append(
        ColumnFilter{.column = {}, .op = FilterOperator::Equals, .value = QStringLiteral("x")});

    const BoundStatement statement = selectPage(query);
    QVERIFY(!statement.sql.contains(QStringLiteral("WHERE")));
    QVERIFY(statement.parameters.isEmpty());
}

void TestTableQuery::aValueListIsSplitOnCommasAndRespectsQuotes() {
    QCOMPARE(splitValueList(QStringLiteral("1,2,3")),
             QStringList({QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3")}));
    // "1, 2," is what people actually type.
    QCOMPARE(splitValueList(QStringLiteral(" 1 , 2 , ")),
             QStringList({QStringLiteral("1"), QStringLiteral("2")}));
    // A value that has to keep its comma is quoted, the way a CSV field is.
    QCOMPARE(splitValueList(QStringLiteral("plain,\"with, comma\"")),
             QStringList({QStringLiteral("plain"), QStringLiteral("with, comma")}));
    QCOMPARE(splitValueList(QStringLiteral("\"say \"\"hi\"\"\"")),
             QStringList({QStringLiteral("say \"hi\"")}));
    QCOMPARE(splitValueList(QString()), QStringList());
}

void TestTableQuery::oneOfBindsEveryElementSeparately() {
    TableQuery query = customers();
    query.filters = {ColumnFilter{.column = QStringLiteral("id"),
                                  .op = FilterOperator::OneOf,
                                  .value = QStringLiteral("1, 2, 3")}};

    const BoundStatement statement = selectPage(query);
    QVERIFY2(statement.sql.contains(QStringLiteral("IN ($1, $2, $3)")), qPrintable(statement.sql));
    // Three parameters, plus whatever paging binds. What matters is that the
    // list did not become one parameter containing commas -- which would
    // compare the column against the literal text "1, 2, 3".
    QVERIFY(statement.parameters.size() >= 3);
    QCOMPARE(statement.parameters.at(0), std::optional<QByteArray>(QByteArray("1")));
    QCOMPARE(statement.parameters.at(2), std::optional<QByteArray>(QByteArray("3")));

    // And a comma inside a quoted element stays inside one parameter.
    query.filters = {ColumnFilter{.column = QStringLiteral("name"),
                                  .op = FilterOperator::NotOneOf,
                                  .value = QStringLiteral("\"a, b\", c")}};
    const BoundStatement quoted = selectPage(query);
    QVERIFY2(quoted.sql.contains(QStringLiteral("NOT IN ($1, $2)")), qPrintable(quoted.sql));
    QCOMPARE(quoted.parameters.at(0), std::optional<QByteArray>(QByteArray("a, b")));
}

void TestTableQuery::anEmptyValueListIsNoFilterRatherThanASyntaxError() {
    // `IN ()` does not parse, and `IN (NULL)` matches nothing at all -- which
    // would look like a table that had emptied itself.
    TableQuery query = customers();
    query.filters = {ColumnFilter{.column = QStringLiteral("id"),
                                  .op = FilterOperator::OneOf,
                                  .value = QStringLiteral("  ,  ")}};

    const BoundStatement statement = selectPage(query);
    QVERIFY2(!statement.sql.contains(QStringLiteral("IN (")), qPrintable(statement.sql));
    QVERIFY2(!statement.sql.contains(QStringLiteral("WHERE")), qPrintable(statement.sql));
}

QTEST_GUILESS_MAIN(TestTableQuery)
#include "tst_tablequery.moc"
