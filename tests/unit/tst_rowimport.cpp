// SPDX-License-Identifier: GPL-3.0-or-later
//
// Turning parsed rows into an INSERT.
//
// A file being imported is the least trusted input this application handles --
// it did not even come from a person at a keyboard -- and it is on a path that
// writes. So the tests here are mostly about what the planner refuses, and
// about the two ways a plausible-looking INSERT writes the wrong thing:
// unnamed columns, and a row whose length does not match the mapping.

#include <QTest>

#include "db/api/RowImport.h"
#include "db/pg/PgRowImport.h"
#include "support/TestSupport.h"

using namespace bazashi::db;

namespace {

ImportTarget targetOf(const QStringList& columns) {
    return ImportTarget{.schema = QStringLiteral("app"),
                        .relation = QStringLiteral("customer"),
                        .columns = columns};
}

ImportRow rowOf(const QList<std::optional<QString>>& values) {
    return values;
}

} // namespace

class TestRowImport : public QObject {
    Q_OBJECT

private slots:
    void oneRowBecomesOneNamedInsert();
    void severalRowsBecomeOneStatement();
    void everyValueIsBoundAndNothingIsInterpolated();
    void nullIsBoundAsNullNotAsTheWord();
    void noTargetIsRefused();
    void noColumnsIsRefused();
    void aColumnMappedTwiceIsRefused();
    void aShortRowIsRefusedRatherThanPadded();
    void aLongRowIsRefusedRatherThanTruncated();
    void anIdentifierWithAQuoteInItCannotEscapeTheColumnList();
    void batchSizeStaysUnderTheProtocolLimit();
    void anOversizedBatchIsRefusedRatherThanSent();
    void noRowsIsNotAnError();

    void copyNamesItsColumns();
    void copyRefusesWhatTheInsertRefuses();
    void copyRowsAreTabSeparatedLines();
    void copyKeepsNullAndTheEmptyStringApart();
    void copyEscapesEverythingThatCouldEndAValueOrARow();
    void copyRefusesARaggedBatchWithoutWritingAnyOfIt();
};

void TestRowImport::oneRowBecomesOneNamedInsert() {
    const ImportPlan plan = pg::planImport(targetOf({QStringLiteral("id"), QStringLiteral("name")}),
                                           {rowOf({QStringLiteral("1"), QStringLiteral("one")})});

    QVERIFY(plan.isUsable());
    // Named columns: an INSERT without them depends on the table's column
    // order, and adding a column silently shifts every value one to the left.
    QCOMPARE(plan.statement.sql,
             QStringLiteral("INSERT INTO \"app\".\"customer\" (\"id\", \"name\") "
                            "VALUES ($1, $2)"));
    QCOMPARE(plan.expectedRows, 1);
    QCOMPARE(plan.statement.parameters.size(), 2);
}

void TestRowImport::severalRowsBecomeOneStatement() {
    // One round trip per batch rather than per row: an import of 100 000 rows
    // that sends 100 000 statements is an import nobody waits for.
    const ImportPlan plan = pg::planImport(
        targetOf({QStringLiteral("id")}),
        {rowOf({QStringLiteral("1")}), rowOf({QStringLiteral("2")}), rowOf({QStringLiteral("3")})});

    QVERIFY(plan.isUsable());
    QCOMPARE(plan.statement.sql,
             QStringLiteral("INSERT INTO \"app\".\"customer\" (\"id\") VALUES ($1), ($2), ($3)"));
    QCOMPARE(plan.expectedRows, 3);
}

void TestRowImport::everyValueIsBoundAndNothingIsInterpolated() {
    const QString hostile = QStringLiteral("'); DROP TABLE customer; --");
    const ImportPlan plan = pg::planImport(targetOf({QStringLiteral("name")}), {rowOf({hostile})});

    QVERIFY(plan.isUsable());
    QVERIFY2(!plan.statement.sql.contains(QStringLiteral("DROP")), qPrintable(plan.statement.sql));
    QCOMPARE(plan.statement.parameters.size(), 1);
    QCOMPARE(plan.statement.parameters.at(0), std::optional<QByteArray>(hostile.toUtf8()));
}

void TestRowImport::nullIsBoundAsNullNotAsTheWord() {
    const ImportPlan plan = pg::planImport(targetOf({QStringLiteral("a"), QStringLiteral("b")}),
                                           {rowOf({std::nullopt, QString()})});

    QVERIFY(plan.isUsable());
    QCOMPARE(plan.statement.parameters.at(0), std::optional<QByteArray>());
    // And the empty string stays the empty string. Conflating the two writes a
    // value nobody chose, and nothing afterwards can tell which rows it hit.
    QCOMPARE(plan.statement.parameters.at(1), std::optional<QByteArray>(QByteArray()));
}

void TestRowImport::noTargetIsRefused() {
    ImportTarget target = targetOf({QStringLiteral("id")});
    target.relation.clear();
    QCOMPARE(pg::planImport(target, {rowOf({QStringLiteral("1")})}).refusal,
             ImportRefusal::NoTarget);
}

void TestRowImport::noColumnsIsRefused() {
    QCOMPARE(pg::planImport(targetOf({}), {rowOf({QStringLiteral("1")})}).refusal,
             ImportRefusal::NoColumns);
}

void TestRowImport::aColumnMappedTwiceIsRefused() {
    // PostgreSQL rejects this too, but late and with a message about the
    // table. Caught here, it points at the mapping the user can actually fix.
    QCOMPARE(pg::planImport(targetOf({QStringLiteral("id"), QStringLiteral("id")}),
                            {rowOf({QStringLiteral("1"), QStringLiteral("2")})})
                 .refusal,
             ImportRefusal::DuplicateColumn);
}

void TestRowImport::aShortRowIsRefusedRatherThanPadded() {
    // Padding with NULL would write a row the file never contained, into a
    // table, silently.
    const ImportPlan plan = pg::planImport(targetOf({QStringLiteral("a"), QStringLiteral("b")}),
                                           {rowOf({QStringLiteral("1")})});
    QCOMPARE(plan.refusal, ImportRefusal::RowLengthMismatch);
    QVERIFY2(plan.statement.sql.isEmpty(), "a refused plan must carry no statement");
}

void TestRowImport::aLongRowIsRefusedRatherThanTruncated() {
    const ImportPlan plan = pg::planImport(targetOf({QStringLiteral("a")}),
                                           {rowOf({QStringLiteral("1"), QStringLiteral("2")})});
    QCOMPARE(plan.refusal, ImportRefusal::RowLengthMismatch);
}

void TestRowImport::anIdentifierWithAQuoteInItCannotEscapeTheColumnList() {
    const ImportPlan plan =
        pg::planImport(targetOf({QStringLiteral("we\"ird")}), {rowOf({QStringLiteral("1")})});
    QVERIFY(plan.isUsable());
    QVERIFY2(plan.statement.sql.contains(QStringLiteral("\"we\"\"ird\"")),
             qPrintable(plan.statement.sql));
}

void TestRowImport::batchSizeStaysUnderTheProtocolLimit() {
    // The wire protocol counts parameters in 16 bits. A caller that picked its
    // own batch size would work on a five-column table and fail on a wide one.
    QCOMPARE(rowsPerBatch(2, 1000), 1000);
    QVERIFY(rowsPerBatch(200, 1000) * 200 <= kMaxBoundParameters);
    QVERIFY(rowsPerBatch(70000, 1000) >= 1);
    QCOMPARE(rowsPerBatch(0, 1000), 0);
    QCOMPARE(rowsPerBatch(2, 0), 1);
}

void TestRowImport::anOversizedBatchIsRefusedRatherThanSent() {
    QList<ImportRow> rows;
    for (int index = 0; index <= kMaxBoundParameters; ++index) {
        rows.append(rowOf({QStringLiteral("x")}));
    }
    QCOMPARE(pg::planImport(targetOf({QStringLiteral("a")}), rows).refusal,
             ImportRefusal::TooManyParameters);
}

void TestRowImport::noRowsIsNotAnError() {
    const ImportPlan plan = pg::planImport(targetOf({QStringLiteral("id")}), {});
    QVERIFY(plan.isUsable());
    QCOMPARE(plan.expectedRows, 0);
    QVERIFY(plan.statement.sql.isEmpty());
}

void TestRowImport::copyNamesItsColumns() {
    const ImportPlan plan =
        pg::planCopy(targetOf({QStringLiteral("id"), QStringLiteral("we\"ird")}));
    QVERIFY(plan.isUsable());
    QCOMPARE(plan.statement.sql,
             QStringLiteral("COPY \"app\".\"customer\" (\"id\", \"we\"\"ird\") FROM STDIN"));
    QVERIFY(plan.statement.parameters.isEmpty());
}

void TestRowImport::copyRefusesWhatTheInsertRefuses() {
    ImportTarget noTable = targetOf({QStringLiteral("a")});
    noTable.relation.clear();
    QCOMPARE(pg::planCopy(noTable).refusal, ImportRefusal::NoTarget);
    QCOMPARE(pg::planCopy(targetOf({})).refusal, ImportRefusal::NoColumns);
    QCOMPARE(pg::planCopy(targetOf({QStringLiteral("a"), QStringLiteral("a")})).refusal,
             ImportRefusal::DuplicateColumn);
}

void TestRowImport::copyRowsAreTabSeparatedLines() {
    QByteArray out;
    QCOMPARE(pg::encodeCopyRows(targetOf({QStringLiteral("a"), QStringLiteral("b")}),
                                {rowOf({QStringLiteral("1"), QStringLiteral("one")}),
                                 rowOf({QStringLiteral("2"), QStringLiteral("zwei ü")})},
                                out),
             ImportRefusal::None);
    QCOMPARE(out, QByteArray("1\tone\n2\tzwei \xc3\xbc\n"));
}

void TestRowImport::copyKeepsNullAndTheEmptyStringApart() {
    QByteArray out;
    QCOMPARE(pg::encodeCopyRows(
                 targetOf({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}),
                 {rowOf({std::nullopt, QString(), QStringLiteral("NULL")})},
                 out),
             ImportRefusal::None);
    // \N is NULL; nothing is the empty string; the word is the word.
    QCOMPARE(out, QByteArray("\\N\t\tNULL\n"));
}

void TestRowImport::copyEscapesEverythingThatCouldEndAValueOrARow() {
    QByteArray out;
    // A value that, unescaped, would split into a second column, a second row,
    // a literal NULL marker and the end-of-data line.
    const QString hostile = QStringLiteral("a\tb\nc\rd\\N\n\\.");
    QCOMPARE(pg::encodeCopyRows(targetOf({QStringLiteral("a")}), {rowOf({hostile})}, out),
             ImportRefusal::None);
    QCOMPARE(out, QByteArray("a\\tb\\nc\\rd\\\\N\\n\\\\.\n"));
    // One line, whatever the value held.
    QCOMPARE(out.count('\n'), 1);
    QCOMPARE(out.count('\t'), 0);
}

void TestRowImport::copyRefusesARaggedBatchWithoutWritingAnyOfIt() {
    QByteArray out("earlier\n");
    QCOMPARE(pg::encodeCopyRows(
                 targetOf({QStringLiteral("a"), QStringLiteral("b")}),
                 {rowOf({QStringLiteral("1"), QStringLiteral("x")}), rowOf({QStringLiteral("2")})},
                 out),
             ImportRefusal::RowLengthMismatch);
    // The good first row was not appended either: a refused block is not
    // half sent.
    QCOMPARE(out, QByteArray("earlier\n"));
}

QTEST_GUILESS_MAIN(TestRowImport)
#include "tst_rowimport.moc"
