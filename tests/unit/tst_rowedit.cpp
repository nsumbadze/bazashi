// SPDX-License-Identifier: GPL-3.0-or-later
//
// Turning grid edits into SQL.
//
// The property this file exists for: an UPDATE or DELETE that cannot name
// exactly one row must never be produced. A grid edit matched on displayed
// values would change every row that happened to look the same, and outside a
// transaction there is no undo. Every refusal below is a statement that was
// not generated.

#include <QTest>

#include "core/sql/Splitter.h"
#include "db/pg/PgRowEdit.h"
#include "support/TestSupport.h"

using namespace bazashi::db;
using bazashi::db::pg::planEdits;

namespace {

ChangeSet against(const QList<RowChange>& changes) {
    return ChangeSet{.schema = QStringLiteral("app"),
                     .relation = QStringLiteral("customer"),
                     .changes = changes};
}

CellValueEdit cell(const QString& column, const QString& value) {
    return CellValueEdit{.column = column, .value = value};
}

CellValueEdit nullCell(const QString& column) {
    return CellValueEdit{.column = column, .value = std::nullopt};
}

QString parameterAt(const BoundStatement& statement, int index) {
    const auto& value = statement.parameters.at(index);
    return value.has_value() ? QString::fromUtf8(*value) : QStringLiteral("<NULL>");
}

} // namespace

class TestRowEdit : public QObject {
    Q_OBJECT

private slots:
    void init();

    void anEmptySetPlansNothingAndRefusesNothing();
    void anUpdateIsQualifiedByItsIdentity();
    void anUpdateWithoutAnIdentityIsRefused();
    void aDeleteWithoutAnIdentityIsRefused();
    void anUpdateWithNothingToSetIsRefused();
    void everyValueIsBoundIncludingTheIdentity();
    void nullIsWrittenAsNullAndNotAsTheWord();
    void aNullIdentityUsesIsNullRatherThanEquals();
    void identifiersAreQuoted();
    void anInsertNamesItsColumns();
    void eachChangeIsExactlyOneStatement();
    void everyStatementIsExpectedToAffectExactlyOneRow();
};

void TestRowEdit::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestRowEdit::anEmptySetPlansNothingAndRefusesNothing() {
    const EditPlan plan = planEdits(against({}));
    QVERIFY(plan.isUsable());
    QVERIFY(plan.statements.isEmpty());

    // A set with no table named is a different matter.
    const EditPlan untargeted = planEdits(ChangeSet{});
    QVERIFY(!untargeted.isUsable());
    QCOMPARE(untargeted.refusal, EditRefusal::NoTarget);
}

void TestRowEdit::anUpdateIsQualifiedByItsIdentity() {
    const EditPlan plan = planEdits(against(
        {RowChange{.kind = RowChangeKind::Update,
                   .identity = {cell(QStringLiteral("id"), QStringLiteral("7"))},
                   .values = {cell(QStringLiteral("email"), QStringLiteral("new@example.com"))}}}));

    QVERIFY(plan.isUsable());
    QCOMPARE(plan.statements.size(), 1);

    const QString sql = plan.statements.first().sql;
    QVERIFY2(sql.contains(QStringLiteral("WHERE \"id\" = $")), qPrintable(sql));
    QVERIFY(sql.contains(QStringLiteral("UPDATE \"app\".\"customer\"")));
}

void TestRowEdit::anUpdateWithoutAnIdentityIsRefused() {
    // This is the whole point. An UPDATE with no WHERE rewrites every row.
    const EditPlan plan = planEdits(against(
        {RowChange{.kind = RowChangeKind::Update,
                   .identity = {},
                   .values = {cell(QStringLiteral("email"), QStringLiteral("x@example.com"))}}}));

    QVERIFY2(!plan.isUsable(), "an unqualified UPDATE was generated");
    QCOMPARE(plan.refusal, EditRefusal::UnidentifiedRow);
    QVERIFY2(plan.statements.isEmpty(), "statements were produced despite the refusal");
}

void TestRowEdit::aDeleteWithoutAnIdentityIsRefused() {
    const EditPlan plan = planEdits(
        against({RowChange{.kind = RowChangeKind::Delete, .identity = {}, .values = {}}}));

    QVERIFY2(!plan.isUsable(), "an unqualified DELETE was generated");
    QCOMPARE(plan.refusal, EditRefusal::UnidentifiedRow);
    QVERIFY(plan.statements.isEmpty());
}

void TestRowEdit::anUpdateWithNothingToSetIsRefused() {
    const EditPlan plan =
        planEdits(against({RowChange{.kind = RowChangeKind::Update,
                                     .identity = {cell(QStringLiteral("id"), QStringLiteral("7"))},
                                     .values = {}}}));
    QCOMPARE(plan.refusal, EditRefusal::NothingToWrite);

    const EditPlan insert = planEdits(
        against({RowChange{.kind = RowChangeKind::Insert, .identity = {}, .values = {}}}));
    QCOMPARE(insert.refusal, EditRefusal::NothingToWrite);
}

void TestRowEdit::everyValueIsBoundIncludingTheIdentity() {
    // A cell holds user input on a path that writes. The identity is user
    // input too -- it came from a cell.
    const QString hostile = QStringLiteral("x'; DROP TABLE app.customer; --");
    const EditPlan plan =
        planEdits(against({RowChange{.kind = RowChangeKind::Update,
                                     .identity = {cell(QStringLiteral("id"), hostile)},
                                     .values = {cell(QStringLiteral("email"), hostile)}}}));

    QVERIFY(plan.isUsable());
    const BoundStatement& statement = plan.statements.first();
    QVERIFY2(!statement.sql.contains(QStringLiteral("DROP")), qPrintable(statement.sql));
    QCOMPARE(statement.parameters.size(), 2);
    QCOMPARE(parameterAt(statement, 0), hostile);
    QCOMPARE(parameterAt(statement, 1), hostile);

    // And what came out is one statement, checked with our own splitter.
    QCOMPARE(bazashi::core::sql::split(statement.sql).size(), size_t{1});
}

void TestRowEdit::nullIsWrittenAsNullAndNotAsTheWord() {
    // Binding the string "NULL" would put four characters into a text column
    // and look like it had worked.
    const EditPlan plan =
        planEdits(against({RowChange{.kind = RowChangeKind::Update,
                                     .identity = {cell(QStringLiteral("id"), QStringLiteral("7"))},
                                     .values = {nullCell(QStringLiteral("email"))}}}));

    QVERIFY(plan.isUsable());
    const BoundStatement& statement = plan.statements.first();
    QCOMPARE(statement.parameters.size(), 2);
    QVERIFY2(!statement.parameters.at(0).has_value(), "NULL was bound as a value");
    QCOMPARE(parameterAt(statement, 1), QStringLiteral("7"));

    // An empty string is not NULL and must survive as one.
    const EditPlan empty =
        planEdits(against({RowChange{.kind = RowChangeKind::Update,
                                     .identity = {cell(QStringLiteral("id"), QStringLiteral("7"))},
                                     .values = {cell(QStringLiteral("email"), QString())}}}));
    QVERIFY(empty.statements.first().parameters.at(0).has_value());
    QCOMPARE(parameterAt(empty.statements.first(), 0), QString());
}

void TestRowEdit::aNullIdentityUsesIsNullRatherThanEquals() {
    // `x = NULL` is never true, so a row whose key column is null would match
    // nothing, affect zero rows, and roll the whole set back for no reason.
    const EditPlan plan = planEdits(
        against({RowChange{.kind = RowChangeKind::Update,
                           .identity = {nullCell(QStringLiteral("optional_key"))},
                           .values = {cell(QStringLiteral("email"), QStringLiteral("a"))}}}));

    QVERIFY(plan.isUsable());
    const QString sql = plan.statements.first().sql;
    QVERIFY2(sql.contains(QStringLiteral("\"optional_key\" IS NULL")), qPrintable(sql));
    QVERIFY2(!sql.contains(QStringLiteral("\"optional_key\" = ")), qPrintable(sql));
}

void TestRowEdit::identifiersAreQuoted() {
    // `order` is reserved and `Mixed Case` is not lower case; both are
    // ordinary column names.
    const EditPlan plan = planEdits(
        ChangeSet{.schema = QStringLiteral("app"),
                  .relation = QStringLiteral("Mixed Case Table"),
                  .changes = {RowChange{
                      .kind = RowChangeKind::Update,
                      .identity = {cell(QStringLiteral("order"), QStringLiteral("1"))},
                      .values = {cell(QStringLiteral("Odd Column"), QStringLiteral("x"))}}}});

    const QString sql = plan.statements.first().sql;
    QVERIFY2(sql.contains(QStringLiteral("\"app\".\"Mixed Case Table\"")), qPrintable(sql));
    QVERIFY2(sql.contains(QStringLiteral("\"Odd Column\" = $")), qPrintable(sql));
    QVERIFY2(sql.contains(QStringLiteral("\"order\" = $")), qPrintable(sql));
}

void TestRowEdit::anInsertNamesItsColumns() {
    // An INSERT without a column list depends on the table's column order,
    // which changes when somebody adds a column.
    const EditPlan plan = planEdits(
        against({RowChange{.kind = RowChangeKind::Insert,
                           .identity = {},
                           .values = {cell(QStringLiteral("email"), QStringLiteral("a@b.c")),
                                      nullCell(QStringLiteral("display_name"))}}}));

    QVERIFY(plan.isUsable());
    const BoundStatement& statement = plan.statements.first();
    QVERIFY2(statement.sql.contains(QStringLiteral("(\"email\", \"display_name\")")),
             qPrintable(statement.sql));
    QCOMPARE(statement.parameters.size(), 2);
    QVERIFY(!statement.parameters.at(1).has_value());
}

void TestRowEdit::eachChangeIsExactlyOneStatement() {
    const EditPlan plan = planEdits(
        against({RowChange{.kind = RowChangeKind::Update,
                           .identity = {cell(QStringLiteral("id"), QStringLiteral("1"))},
                           .values = {cell(QStringLiteral("email"), QStringLiteral("a"))}},
                 RowChange{.kind = RowChangeKind::Delete,
                           .identity = {cell(QStringLiteral("id"), QStringLiteral("2"))},
                           .values = {}},
                 RowChange{.kind = RowChangeKind::Insert,
                           .identity = {},
                           .values = {cell(QStringLiteral("email"), QStringLiteral("c"))}}}));

    QVERIFY(plan.isUsable());
    QCOMPARE(plan.statements.size(), 3);
    for (const BoundStatement& statement : plan.statements) {
        // The extended protocol refuses multi-statement text anyway; this
        // catches a composition bug before the server has to.
        QCOMPARE(bazashi::core::sql::split(statement.sql).size(), size_t{1});
        QVERIFY(!statement.parameters.isEmpty());
    }
}

void TestRowEdit::everyStatementIsExpectedToAffectExactlyOneRow() {
    // The caller checks this after running each statement. Zero rows means the
    // row changed underneath the user; several means the identity was not
    // unique after all. Either way the set is rolled back.
    const EditPlan plan = planEdits(
        against({RowChange{.kind = RowChangeKind::Update,
                           .identity = {cell(QStringLiteral("id"), QStringLiteral("1"))},
                           .values = {cell(QStringLiteral("email"), QStringLiteral("a"))}}}));
    QCOMPARE(plan.expectedRowsPerStatement, 1);
}

QTEST_GUILESS_MAIN(TestRowEdit)
#include "tst_rowedit.moc"
