// SPDX-License-Identifier: GPL-3.0-or-later
//
// Applying grid edits against a real server.
//
// The composition is unit-tested. What needs a database is the discipline
// around it: every statement runs inside one transaction, every statement must
// affect exactly one row, and anything else rolls the whole set back rather
// than committing half of it. The "affected exactly one row" check is the
// difference between an editable grid and a way to quietly rewrite a table.

#include <QCoreApplication>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <memory>

#include "PgTestFixture.h"
#include "app/Connection.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

core::QuerySourceSpan wholeBuffer(const QString& sql) {
    core::QuerySourceSpan span;
    span.submittedText = sql;
    span.editorLengthUtf16 = static_cast<int>(sql.size());
    return span;
}

db::CellValueEdit cell(const QString& column, const QString& value) {
    return db::CellValueEdit{.column = column, .value = value};
}

} // namespace

class TestRowApply : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void anUpdateChangesExactlyTheRowItNamed();
    void aChangeMatchingNoRowRollsTheWholeSetBack();
    void aChangeMatchingSeveralRowsRollsTheWholeSetBack();
    void anInsertAndADeleteApplyTogether();
    void aRefusedPlanSendsNothingAtAll();
    void anOpenUserTransactionBlocksEditing();

private:
    std::unique_ptr<app::Connection> open();
    db::CommandSummary run(app::Connection& connection, const QString& sql);
    QString readBack(app::Connection& connection, const QString& sql);
    [[nodiscard]] static QString table();
    [[nodiscard]] static db::ChangeSet against(const QList<db::RowChange>& changes);
};

QString TestRowApply::table() {
    // Lower-cased deliberately: the planner quotes identifiers, and an
    // unquoted CREATE TABLE folds them, so a mixed-case name here would fail
    // to match -- which is the quoting working, not a bug worth reproducing in
    // every test in this file.
    return QStringLiteral("edit_%1").arg(QString::fromUtf8(QTest::currentTestFunction()).toLower());
}

db::ChangeSet TestRowApply::against(const QList<db::RowChange>& changes) {
    return db::ChangeSet{.schema = QStringLiteral("app"), .relation = table(), .changes = changes};
}

void TestRowApply::init() {
    // The pattern form, not the zero-argument overload: that one arrived in
    // Qt 6.8 and this project supports 6.4. It also scopes the check to the
    // warnings that matter here -- thread affinity and object lifetime.
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    auto connection = open();
    QVERIFY(connection);
    // Dropped first: a run that failed part-way leaves its table behind, and
    // the next run should not inherit that instead of reporting its own
    // problem.
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.%1").arg(table()));
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE TABLE app.%1 (id int PRIMARY KEY, tag text, note text)")
                     .arg(table()))
                 .error.isError());
    QVERIFY(
        !run(*connection,
             QStringLiteral("INSERT INTO app.%1 VALUES (1,'a','one'),(2,'a','two'),(3,'b','three')")
                 .arg(table()))
             .error.isError());
}

void TestRowApply::cleanup() {
    auto connection = open();
    if (connection) {
        run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.%1").arg(table()));
    }
}

std::unique_ptr<app::Connection> TestRowApply::open() {
    auto connection = std::make_unique<app::Connection>(test::configFromDsn());
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    return test::waitForCount(opened, 1, 15000) ? std::move(connection) : nullptr;
}

db::CommandSummary TestRowApply::run(app::Connection& connection, const QString& sql) {
    QSignalSpy finished(&connection, &app::Connection::resultFinished);
    connection.execute(sql, wholeBuffer(sql));
    if (!test::waitForCount(finished, 1, 15000)) {
        return {};
    }
    return finished.at(0).at(1).value<db::CommandSummary>();
}

QString TestRowApply::readBack(app::Connection& connection, const QString& sql) {
    QString value;
    auto binding = QObject::connect(
        &connection,
        &app::Connection::rowsChunk,
        this,
        [&value](quint64, const db::ResultChunkPtr& chunk) { value = chunk->value(0, 0).text; });
    run(connection, sql);
    QObject::disconnect(binding);
    return value;
}

void TestRowApply::anUpdateChangesExactlyTheRowItNamed() {
    auto connection = open();
    QVERIFY(connection);

    QSignalSpy applied(connection.get(), &app::Connection::editsApplied);
    QSignalSpy failed(connection.get(), &app::Connection::editsFailed);

    QVERIFY(connection->applyChanges(against(
        {db::RowChange{.kind = db::RowChangeKind::Update,
                       .identity = {cell(QStringLiteral("id"), QStringLiteral("2"))},
                       .values = {cell(QStringLiteral("note"), QStringLiteral("edited"))}}})));

    QVERIFY(test::waitForCount(applied, 1, 20000));
    QCOMPARE(failed.count(), 0);
    QCOMPARE(applied.at(0).at(0).toInt(), 1);

    QCOMPARE(
        readBack(*connection, QStringLiteral("SELECT note FROM app.%1 WHERE id = 2").arg(table())),
        QStringLiteral("edited"));
    // And the rows it did not name are untouched.
    QCOMPARE(
        readBack(*connection, QStringLiteral("SELECT note FROM app.%1 WHERE id = 1").arg(table())),
        QStringLiteral("one"));
    // The transaction is closed, not left open on the shared session.
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
}

void TestRowApply::aChangeMatchingNoRowRollsTheWholeSetBack() {
    // The row moved underneath the user between reading it and writing it.
    // Committing the rest would save half of what they asked for.
    auto connection = open();
    QVERIFY(connection);

    QSignalSpy applied(connection.get(), &app::Connection::editsApplied);
    QSignalSpy failed(connection.get(), &app::Connection::editsFailed);

    QVERIFY(connection->applyChanges(against(
        {db::RowChange{.kind = db::RowChangeKind::Update,
                       .identity = {cell(QStringLiteral("id"), QStringLiteral("1"))},
                       .values = {cell(QStringLiteral("note"), QStringLiteral("first"))}},
         db::RowChange{.kind = db::RowChangeKind::Update,
                       .identity = {cell(QStringLiteral("id"), QStringLiteral("999"))},
                       .values = {cell(QStringLiteral("note"), QStringLiteral("nowhere"))}}})));

    QVERIFY(test::waitForCount(failed, 1, 20000));
    QCOMPARE(applied.count(), 0);
    const auto error = failed.at(0).at(0).value<core::Error>();
    QVERIFY2(error.message().contains(QStringLiteral("0 rows")), qPrintable(error.message()));

    // The first change is gone too. That is the point of the transaction.
    QCOMPARE(
        readBack(*connection, QStringLiteral("SELECT note FROM app.%1 WHERE id = 1").arg(table())),
        QStringLiteral("one"));
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
}

void TestRowApply::aChangeMatchingSeveralRowsRollsTheWholeSetBack() {
    // An identity that is not unique. The grid believes it addressed one row;
    // the server would have rewritten two, and the second was never on screen.
    auto connection = open();
    QVERIFY(connection);

    QSignalSpy applied(connection.get(), &app::Connection::editsApplied);
    QSignalSpy failed(connection.get(), &app::Connection::editsFailed);

    QVERIFY(connection->applyChanges(against(
        {db::RowChange{.kind = db::RowChangeKind::Update,
                       .identity = {cell(QStringLiteral("tag"), QStringLiteral("a"))},
                       .values = {cell(QStringLiteral("note"), QStringLiteral("both"))}}})));

    QVERIFY(test::waitForCount(failed, 1, 20000));
    QCOMPARE(applied.count(), 0);
    const auto error = failed.at(0).at(0).value<core::Error>();
    QVERIFY2(error.message().contains(QStringLiteral("2 rows")), qPrintable(error.message()));

    QCOMPARE(
        readBack(*connection, QStringLiteral("SELECT note FROM app.%1 WHERE id = 1").arg(table())),
        QStringLiteral("one"));
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
}

void TestRowApply::anInsertAndADeleteApplyTogether() {
    auto connection = open();
    QVERIFY(connection);

    QSignalSpy applied(connection.get(), &app::Connection::editsApplied);

    QVERIFY(connection->applyChanges(
        against({db::RowChange{.kind = db::RowChangeKind::Insert,
                               .identity = {},
                               .values = {cell(QStringLiteral("id"), QStringLiteral("4")),
                                          cell(QStringLiteral("tag"), QStringLiteral("c")),
                                          db::CellValueEdit{.column = QStringLiteral("note"),
                                                            .value = std::nullopt}}},
                 db::RowChange{.kind = db::RowChangeKind::Delete,
                               .identity = {cell(QStringLiteral("id"), QStringLiteral("3"))},
                               .values = {}}})));

    QVERIFY(test::waitForCount(applied, 1, 20000));
    QCOMPARE(applied.at(0).at(0).toInt(), 2);

    QCOMPARE(readBack(*connection,
                      QStringLiteral("SELECT count(*) FROM app.%1 WHERE id = 3").arg(table())),
             QStringLiteral("0"));
    // NULL was written as NULL, not as the word.
    QCOMPARE(readBack(*connection,
                      QStringLiteral("SELECT note IS NULL FROM app.%1 WHERE id = 4").arg(table())),
             QStringLiteral("t"));
}

void TestRowApply::aRefusedPlanSendsNothingAtAll() {
    // An unqualified UPDATE is refused before a transaction is even opened.
    auto connection = open();
    QVERIFY(connection);

    QSignalSpy failed(connection.get(), &app::Connection::editsFailed);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);

    QVERIFY2(!connection->applyChanges(against(
                 {db::RowChange{.kind = db::RowChangeKind::Update,
                                .identity = {},
                                .values = {cell(QStringLiteral("note"), QStringLiteral("x"))}}})),
             "an unqualified update was accepted");

    QCOMPARE(failed.count(), 1);
    QCOMPARE(finished.count(), 0);
    QCOMPARE(connection->transactionState(), db::TransactionState::Idle);
}

void TestRowApply::anOpenUserTransactionBlocksEditing() {
    // Our COMMIT would commit whatever the user had open as well.
    auto connection = open();
    QVERIFY(connection);
    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());
    QCOMPARE(connection->transactionState(), db::TransactionState::Active);

    QSignalSpy failed(connection.get(), &app::Connection::editsFailed);
    QVERIFY(!connection->applyChanges(
        against({db::RowChange{.kind = db::RowChangeKind::Update,
                               .identity = {cell(QStringLiteral("id"), QStringLiteral("1"))},
                               .values = {cell(QStringLiteral("note"), QStringLiteral("x"))}}})));
    QCOMPARE(failed.count(), 1);

    QVERIFY(connection->rollback() != 0);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    QVERIFY(test::waitForCount(finished, 1, 15000));
}

BAZASHI_INTEGRATION_MAIN(TestRowApply)
#include "tst_rowapply.moc"
