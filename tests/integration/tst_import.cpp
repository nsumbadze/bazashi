// SPDX-License-Identifier: GPL-3.0-or-later
//
// Importing a file into a real table.
//
// The parser and the statement composition are unit-tested. What needs a
// server is the promise the feature makes: all rows or none. A file that
// stops importing halfway leaves a table nobody can reason about -- neither
// what it held before nor what the file describes -- so every failure here is
// checked by reading the table back, not by reading the signal.
//
// The interesting failures are late ones: a bad line in the middle of a large
// file, after thousands of rows have already been sent to the server.

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

#include "PgTestFixture.h"
#include "app/Connection.h"
#include "app/CsvImportSource.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

core::QuerySourceSpan wholeBuffer(const QString& sql) {
    core::QuerySourceSpan span;
    span.submittedText = sql;
    span.editorLengthUtf16 = static_cast<int>(sql.size());
    return span;
}

} // namespace

class TestImport : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void everyRowInTheFileLandsInTheTable();
    void nullAndTheEmptyStringSurviveTheRoundTrip();
    void valuesAreTypedByTheColumnTheyGoInto();
    void aBadLineInTheMiddleLeavesTheTableUntouched();
    void aRowThatViolatesAConstraintRollsTheWholeImportBack();
    void aFileLargerThanOneBatchStillCommitsAtOnce();
    void anEmptyFileImportsNothingAndIsNotAnError();
    void columnsAreFilledByTheMappingNotByPosition();
    void anOpenUserTransactionBlocksImporting();
    void valuesThatLookLikeCopySyntaxSurviveIntact();
    void aTriggerThatSkipsRowsFailsTheWholeImport();

private:
    [[nodiscard]] std::unique_ptr<app::Connection> open();
    db::CommandSummary run(app::Connection& connection, const QString& sql);
    [[nodiscard]] QString readBack(app::Connection& connection, const QString& sql);
    [[nodiscard]] static QString table();
    /// Writes `text` into the test's temporary directory and returns the path.
    [[nodiscard]] QString fileWith(const QByteArray& text);
    /// Runs an import and returns true when it finished; `message` carries the
    /// failure when it did not.
    bool importFile(app::Connection& connection,
                    const QString& path,
                    const QStringList& columns,
                    const QList<int>& sources,
                    QString& message,
                    qint64* rows = nullptr,
                    int batch = app::Connection::kDefaultImportBatch);

    QTemporaryDir m_directory;
};

QString TestImport::table() {
    return QStringLiteral("imp_%1").arg(QString::fromUtf8(QTest::currentTestFunction()).toLower());
}

std::unique_ptr<app::Connection> TestImport::open() {
    auto connection = std::make_unique<app::Connection>(test::configFromDsn());
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    return test::waitForCount(opened, 1, 15000) ? std::move(connection) : nullptr;
}

db::CommandSummary TestImport::run(app::Connection& connection, const QString& sql) {
    QSignalSpy finished(&connection, &app::Connection::resultFinished);
    connection.execute(sql, wholeBuffer(sql));
    if (!test::waitForCount(finished, 1, 15000)) {
        return {};
    }
    return finished.at(0).at(1).value<db::CommandSummary>();
}

QString TestImport::readBack(app::Connection& connection, const QString& sql) {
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

QString TestImport::fileWith(const QByteArray& text) {
    const QString path = m_directory.filePath(
        QStringLiteral("%1.csv").arg(QString::fromUtf8(QTest::currentTestFunction())));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return {};
    }
    file.write(text);
    file.close();
    return path;
}

bool TestImport::importFile(app::Connection& connection,
                            const QString& path,
                            const QStringList& columns,
                            const QList<int>& sources,
                            QString& message,
                            qint64* rows,
                            int batch) {
    auto device = std::make_unique<QFile>(path);
    if (!device->open(QIODevice::ReadOnly)) {
        message = device->errorString();
        return false;
    }

    auto source =
        std::make_shared<app::CsvImportSource>(std::move(device), ',', /*hasHeader=*/true, sources);

    QSignalSpy finished(&connection, &app::Connection::importFinished);
    QSignalSpy failed(&connection, &app::Connection::importFailed);

    const db::ImportTarget target{
        .schema = QStringLiteral("app"), .relation = table(), .columns = columns};
    if (!connection.importRows(target, source, batch)) {
        message = failed.isEmpty() ? QStringLiteral("import refused")
                                   : failed.at(0).at(0).value<core::Error>().message();
        return false;
    }

    // Waits for *either* outcome. Waiting on `finished` alone would burn the
    // whole timeout on every test whose whole point is that the import fails.
    QElapsedTimer elapsed;
    elapsed.start();
    while (finished.isEmpty() && failed.isEmpty() && elapsed.elapsed() < 20000) {
        QTest::qWait(5);
    }
    if (finished.isEmpty() && failed.isEmpty()) {
        message = QStringLiteral("neither finished nor failed within the timeout");
        return false;
    }
    if (!failed.isEmpty()) {
        message = failed.at(0).at(0).value<core::Error>().message();
        return false;
    }
    if (rows != nullptr) {
        *rows = finished.at(0).at(0).toLongLong();
    }
    return true;
}

void TestImport::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    QVERIFY(m_directory.isValid());

    auto connection = open();
    QVERIFY(connection);
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.%1").arg(table()));
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE TABLE app.%1 (id int PRIMARY KEY, name text, joined date)")
                     .arg(table()))
                 .error.isError());
}

void TestImport::cleanup() {
    auto connection = open();
    if (connection) {
        run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.%1").arg(table()));
    }
}

void TestImport::everyRowInTheFileLandsInTheTable() {
    auto connection = open();
    QVERIFY(connection);

    const QString path = fileWith("id,name\n1,one\n2,two\n3,three\n");
    QVERIFY(!path.isEmpty());

    QString message;
    qint64 rows = 0;
    QVERIFY2(importFile(*connection,
                        path,
                        {QStringLiteral("id"), QStringLiteral("name")},
                        {0, 1},
                        message,
                        &rows),
             qPrintable(message));
    QCOMPARE(rows, qint64{3});
    QCOMPARE(readBack(*connection, QStringLiteral("SELECT count(*) FROM app.%1").arg(table())),
             QStringLiteral("3"));
    QCOMPARE(
        readBack(*connection, QStringLiteral("SELECT name FROM app.%1 WHERE id = 2").arg(table())),
        QStringLiteral("two"));
}

void TestImport::nullAndTheEmptyStringSurviveTheRoundTrip() {
    auto connection = open();
    QVERIFY(connection);

    // Bare is NULL, "" is the empty string -- the same convention the exporter
    // writes. If these two ever disagree, an export of this application is not
    // importable by it.
    const QString path = fileWith("id,name\n1,\n2,\"\"\n");
    QString message;
    QVERIFY2(
        importFile(
            *connection, path, {QStringLiteral("id"), QStringLiteral("name")}, {0, 1}, message),
        qPrintable(message));

    QCOMPARE(readBack(*connection,
                      QStringLiteral("SELECT name IS NULL FROM app.%1 WHERE id = 1").arg(table())),
             QStringLiteral("t"));
    QCOMPARE(readBack(*connection,
                      QStringLiteral("SELECT name IS NULL FROM app.%1 WHERE id = 2").arg(table())),
             QStringLiteral("f"));
    QCOMPARE(readBack(*connection,
                      QStringLiteral("SELECT length(name) FROM app.%1 WHERE id = 2").arg(table())),
             QStringLiteral("0"));
}

void TestImport::valuesAreTypedByTheColumnTheyGoInto() {
    auto connection = open();
    QVERIFY(connection);

    // Parameters are sent untyped so PostgreSQL infers each from the column it
    // is going into and runs that type's own input function. Guessing types on
    // our side would mean reimplementing the parser for dates and numerics,
    // and then disagreeing with the server about them.
    const QString path = fileWith("id,joined\n1,2024-03-05\n");
    QString message;
    QVERIFY2(
        importFile(
            *connection, path, {QStringLiteral("id"), QStringLiteral("joined")}, {0, 1}, message),
        qPrintable(message));

    QCOMPARE(
        readBack(*connection,
                 QStringLiteral("SELECT extract(month from joined)::int FROM app.%1").arg(table())),
        QStringLiteral("3"));
}

void TestImport::aBadLineInTheMiddleLeavesTheTableUntouched() {
    auto connection = open();
    QVERIFY(connection);

    // The failure that matters: the first batch has already been sent and
    // accepted when line 5 turns out to be ragged. Committing what got through
    // would leave a table that is neither the old one nor the file.
    const QString path = fileWith("id,name\n1,one\n2,two\n3,three\n4,four,extra\n5,five\n");
    QString message;
    QVERIFY2(!importFile(*connection,
                         path,
                         {QStringLiteral("id"), QStringLiteral("name")},
                         {0, 1},
                         message,
                         nullptr,
                         /*batch=*/2),
             "a ragged line must fail the import");
    QVERIFY2(message.contains(QStringLiteral("5")), qPrintable(message));

    QCOMPARE(readBack(*connection, QStringLiteral("SELECT count(*) FROM app.%1").arg(table())),
             QStringLiteral("0"));
}

void TestImport::aRowThatViolatesAConstraintRollsTheWholeImportBack() {
    auto connection = open();
    QVERIFY(connection);

    const QString path = fileWith("id,name\n1,one\n2,two\n1,duplicate\n");
    QString message;
    QVERIFY2(!importFile(*connection,
                         path,
                         {QStringLiteral("id"), QStringLiteral("name")},
                         {0, 1},
                         message,
                         nullptr,
                         /*batch=*/1),
             "a duplicate key must fail the import");

    // Not "two rows imported and one skipped". The server rejected part of the
    // file, so none of it is in the table.
    QCOMPARE(readBack(*connection, QStringLiteral("SELECT count(*) FROM app.%1").arg(table())),
             QStringLiteral("0"));
}

void TestImport::aFileLargerThanOneBatchStillCommitsAtOnce() {
    auto connection = open();
    QVERIFY(connection);

    QByteArray text = "id,name\n";
    for (int index = 1; index <= 250; ++index) {
        text += QByteArray::number(index) + ",name" + QByteArray::number(index) + "\n";
    }
    const QString path = fileWith(text);

    QSignalSpy progress(connection.get(), &app::Connection::importProgress);
    QString message;
    qint64 rows = 0;
    QVERIFY2(importFile(*connection,
                        path,
                        {QStringLiteral("id"), QStringLiteral("name")},
                        {0, 1},
                        message,
                        &rows,
                        /*batch=*/40),
             qPrintable(message));

    QCOMPARE(rows, qint64{250});
    QCOMPARE(readBack(*connection, QStringLiteral("SELECT count(*) FROM app.%1").arg(table())),
             QStringLiteral("250"));
    // Several batches, so a long import is visibly moving rather than hung.
    QVERIFY2(progress.size() > 1,
             qPrintable(QStringLiteral("only %1 progress reports").arg(progress.size())));
}

void TestImport::anEmptyFileImportsNothingAndIsNotAnError() {
    auto connection = open();
    QVERIFY(connection);

    const QString path = fileWith("id,name\n");
    QString message;
    qint64 rows = -1;
    QVERIFY2(importFile(*connection,
                        path,
                        {QStringLiteral("id"), QStringLiteral("name")},
                        {0, 1},
                        message,
                        &rows),
             qPrintable(message));
    QCOMPARE(rows, qint64{0});
}

void TestImport::columnsAreFilledByTheMappingNotByPosition() {
    auto connection = open();
    QVERIFY(connection);

    // The file's columns are in a different order than the table's, and one of
    // them is not imported at all. A planner that trusted position would put
    // the name in the id column and fail -- or worse, succeed.
    const QString path = fileWith("name,ignored,id\nalice,x,7\n");
    QString message;
    QVERIFY2(
        importFile(
            *connection, path, {QStringLiteral("id"), QStringLiteral("name")}, {2, 0}, message),
        qPrintable(message));

    QCOMPARE(
        readBack(*connection, QStringLiteral("SELECT name FROM app.%1 WHERE id = 7").arg(table())),
        QStringLiteral("alice"));
}

void TestImport::anOpenUserTransactionBlocksImporting() {
    auto connection = open();
    QVERIFY(connection);

    // Our COMMIT would commit the user's work along with the import.
    QVERIFY(!run(*connection, QStringLiteral("BEGIN")).error.isError());

    const QString path = fileWith("id,name\n1,one\n");
    QString message;
    QVERIFY(!importFile(
        *connection, path, {QStringLiteral("id"), QStringLiteral("name")}, {0, 1}, message));
    QVERIFY2(message.contains(QStringLiteral("transaction")), qPrintable(message));

    run(*connection, QStringLiteral("ROLLBACK"));
}

void TestImport::valuesThatLookLikeCopySyntaxSurviveIntact() {
    auto connection = open();
    QVERIFY(connection);

    // Each of these means something to COPY's text format: a column break, a
    // row break, an escape, the NULL marker and the end-of-data line. They
    // arrive as data and must leave as the same data.
    const QString path = fileWith("id,name\n"
                                  "1,\"a\tb\"\n"
                                  "2,\"line one\nline two\"\n"
                                  "3,\"back\\slash\"\n"
                                  "4,\\N\n"
                                  "5,\\.\n");
    QString message;
    qint64 rows = 0;
    QVERIFY2(importFile(*connection,
                        path,
                        {QStringLiteral("id"), QStringLiteral("name")},
                        {0, 1},
                        message,
                        &rows),
             qPrintable(message));
    QCOMPARE(rows, qint64{5});

    const auto nameOf = [&](int id) {
        return readBack(
            *connection,
            QStringLiteral("SELECT name FROM app.%1 WHERE id = %2").arg(table()).arg(id));
    };
    QCOMPARE(nameOf(1), QStringLiteral("a\tb"));
    QCOMPARE(nameOf(2), QStringLiteral("line one\nline two"));
    QCOMPARE(nameOf(3), QStringLiteral("back\\slash"));
    QCOMPARE(nameOf(4), QStringLiteral("\\N"));
    QCOMPARE(nameOf(5), QStringLiteral("\\."));
    QCOMPARE(
        readBack(*connection,
                 QStringLiteral("SELECT count(*) FROM app.%1 WHERE name IS NULL").arg(table())),
        QStringLiteral("0"));
}

void TestImport::aTriggerThatSkipsRowsFailsTheWholeImport() {
    auto connection = open();
    QVERIFY(connection);

    // A BEFORE trigger that returns NULL drops the row without an error. The
    // server's count then disagrees with what was sent, and that is the only
    // sign: the import must fail on it rather than commit two rows of three.
    const QString function = QStringLiteral("app.%1_skip").arg(table());
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE OR REPLACE FUNCTION %1() RETURNS trigger LANGUAGE plpgsql "
                                "AS $$BEGIN IF NEW.id = 2 THEN RETURN NULL; END IF; RETURN NEW; "
                                "END$$")
                     .arg(function))
                 .error.isError());
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE TRIGGER skip_two BEFORE INSERT ON app.%1 FOR EACH ROW "
                                "EXECUTE FUNCTION %2()")
                     .arg(table(), function))
                 .error.isError());

    const QString path = fileWith("id,name\n1,one\n2,two\n3,three\n");
    QString message;
    const bool imported = importFile(
        *connection, path, {QStringLiteral("id"), QStringLiteral("name")}, {0, 1}, message);
    const QString left =
        readBack(*connection, QStringLiteral("SELECT count(*) FROM app.%1").arg(table()));
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.%1").arg(table()));
    run(*connection, QStringLiteral("DROP FUNCTION IF EXISTS %1()").arg(function));

    QVERIFY2(!imported, "a skipped row must fail the import");
    QVERIFY2(message.contains(QStringLiteral("3 rows were sent")), qPrintable(message));
    QCOMPARE(left, QStringLiteral("0"));
}

BAZASHI_INTEGRATION_MAIN(TestImport)
#include "tst_import.moc"
