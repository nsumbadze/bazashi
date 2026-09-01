// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exporting a result.
//
// Every case here is a value that a naive writer mangles: a comma, a quote, a
// newline inside a field, a control character, and -- the one that costs a
// round trip -- the difference between NULL and the empty string. An export
// that conflates those is an export you cannot import back.

#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <memory>

#include "db/api/ResultExport.h"
#include "support/TestSupport.h"

using namespace bazashi::db;

namespace {

/// A chunk of rows; `std::nullopt` is SQL NULL.
ResultChunkPtr chunkOf(const QList<QList<std::optional<QString>>>& rows, int columns) {
    auto chunk = std::make_shared<ResultChunk>(columns);
    for (const auto& row : rows) {
        for (const auto& cell : row) {
            if (!cell.has_value()) {
                chunk->appendNull();
                continue;
            }
            const QByteArray bytes = cell->toUtf8();
            chunk->appendValue(bytes.constData(), static_cast<int>(bytes.size()), false);
        }
    }
    return chunk;
}

QList<ColumnMeta> columnsNamed(const QStringList& names) {
    QList<ColumnMeta> columns;
    for (const QString& name : names) {
        columns.append(ColumnMeta{.name = name});
    }
    return columns;
}

QString exported(const QList<ColumnMeta>& columns,
                 const ResultChunkPtr& chunk,
                 const ExportOptions& options) {
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    ResultExporter exporter(buffer, columns, options);
    if (!exporter.begin() || !exporter.writeChunk(*chunk) || !exporter.end()) {
        return QStringLiteral("<<error: %1>>").arg(exporter.error());
    }
    return QString::fromUtf8(buffer.data());
}

} // namespace

class TestResultExport : public QObject {
    Q_OBJECT

private slots:
    void init();

    void csvWritesAHeaderAndOneLinePerRow();
    void csvQuotesOnlyWhenItHasTo();
    void csvKeepsNullAndTheEmptyStringApart();
    void csvHonoursADifferentDelimiter();
    void jsonIsParseableAndKeepsNullApart();
    void jsonEscapesControlCharacters();
    void jsonOfNoRowsIsStillAnArray();
    void sqlNamesItsColumnsAndQuotesItsValues();
    void sqlWritesNullAsNullNotAsTheWord();
    void severalChunksProduceOneDocument();
    void aFailedWriteIsReportedNotSwallowed();
    void onlyTheChosenColumnsAreWritten();
};

void TestResultExport::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestResultExport::csvWritesAHeaderAndOneLinePerRow() {
    const QString out = exported(columnsNamed({QStringLiteral("id"), QStringLiteral("name")}),
                                 chunkOf({{QStringLiteral("1"), QStringLiteral("one")},
                                          {QStringLiteral("2"), QStringLiteral("two")}},
                                         2),
                                 ExportOptions{});
    QCOMPARE(out, QStringLiteral("id,name\n1,one\n2,two\n"));
}

void TestResultExport::csvQuotesOnlyWhenItHasTo() {
    // Quoting everything is valid but unreadable; quoting nothing corrupts the
    // file. RFC 4180 says: the delimiter, a quote, or a line break.
    const QString out = exported(columnsNamed({QStringLiteral("v")}),
                                 chunkOf({{QStringLiteral("plain")},
                                          {QStringLiteral("has,comma")},
                                          {QStringLiteral("has\"quote")},
                                          {QStringLiteral("has\nnewline")}},
                                         1),
                                 ExportOptions{});

    QCOMPARE(out, QStringLiteral("v\nplain\n\"has,comma\"\n\"has\"\"quote\"\n\"has\nnewline\"\n"));
}

void TestResultExport::csvKeepsNullAndTheEmptyStringApart() {
    // The distinction the whole format hinges on. PostgreSQL's own COPY CSV
    // writes NULL as an empty unquoted field and '' as "", and a file that
    // does otherwise cannot be imported back faithfully.
    const QString out = exported(columnsNamed({QStringLiteral("a"), QStringLiteral("b")}),
                                 chunkOf({{std::nullopt, QString()}}, 2),
                                 ExportOptions{});
    QCOMPARE(out, QStringLiteral("a,b\n,\"\"\n"));
}

void TestResultExport::csvHonoursADifferentDelimiter() {
    ExportOptions options;
    options.delimiter = QLatin1Char('\t');
    const QString out = exported(columnsNamed({QStringLiteral("a"), QStringLiteral("b")}),
                                 chunkOf({{QStringLiteral("x,y"), QStringLiteral("z")}}, 2),
                                 options);
    // A comma is no longer special, so the value is not quoted for it.
    QCOMPARE(out, QStringLiteral("a\tb\nx,y\tz\n"));

    // The chosen delimiter is.
    const QString tabbed = exported(
        columnsNamed({QStringLiteral("a")}), chunkOf({{QStringLiteral("x\ty")}}, 1), options);
    QCOMPARE(tabbed, QStringLiteral("a\n\"x\ty\"\n"));
}

void TestResultExport::jsonIsParseableAndKeepsNullApart() {
    const QString out = exported(
        columnsNamed({QStringLiteral("id"), QStringLiteral("note")}),
        chunkOf({{QStringLiteral("1"), std::nullopt}, {QStringLiteral("2"), QString()}}, 2),
        ExportOptions{.format = ExportFormat::Json,
                      .delimiter = QLatin1Char(','),
                      .includeHeader = true,
                      .qualifiedTable = {},
                      .columns = {}});

    // Parsed rather than string-matched: what matters is that a JSON reader
    // accepts it, not that it looks the way we happened to format it.
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(out.toUtf8(), &error);
    QCOMPARE(error.error, QJsonParseError::NoError);
    QVERIFY(document.isArray());

    const QJsonArray rows = document.array();
    QCOMPARE(rows.size(), 2);
    QVERIFY2(rows.at(0).toObject().value(QStringLiteral("note")).isNull(),
             "NULL should be JSON null");
    QCOMPARE(rows.at(1).toObject().value(QStringLiteral("note")).toString(), QString());
    QVERIFY2(!rows.at(1).toObject().value(QStringLiteral("note")).isNull(),
             "the empty string should not be JSON null");
}

void TestResultExport::jsonEscapesControlCharacters() {
    // A raw control character in a JSON string is not legal, and a file
    // containing one is a file no parser will read back.
    const QString out = exported(columnsNamed({QStringLiteral("v")}),
                                 chunkOf({{QStringLiteral("ab\tc")}}, 1),
                                 ExportOptions{.format = ExportFormat::Json,
                                               .delimiter = QLatin1Char(','),
                                               .includeHeader = true,
                                               .qualifiedTable = {},
                                               .columns = {}});

    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(out.toUtf8(), &error);
    QCOMPARE(error.error, QJsonParseError::NoError);
    QCOMPARE(document.array().at(0).toObject().value(QStringLiteral("v")).toString(),
             QStringLiteral("ab\tc"));
}

void TestResultExport::jsonOfNoRowsIsStillAnArray() {
    const QString out = exported(columnsNamed({QStringLiteral("v")}),
                                 chunkOf({}, 1),
                                 ExportOptions{.format = ExportFormat::Json,
                                               .delimiter = QLatin1Char(','),
                                               .includeHeader = true,
                                               .qualifiedTable = {},
                                               .columns = {}});
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(out.toUtf8(), &error);
    QCOMPARE(error.error, QJsonParseError::NoError);
    QVERIFY(document.isArray());
    QCOMPARE(document.array().size(), 0);
}

void TestResultExport::sqlNamesItsColumnsAndQuotesItsValues() {
    ExportOptions options;
    options.format = ExportFormat::SqlInsert;
    options.qualifiedTable = QStringLiteral("\"app\".\"customer\"");

    const QString out = exported(columnsNamed({QStringLiteral("id"), QStringLiteral("note")}),
                                 chunkOf({{QStringLiteral("1"), QStringLiteral("it's here")}}, 2),
                                 options);

    // Named columns, because an INSERT without them depends on the table's
    // column order -- which changes when somebody adds a column.
    QVERIFY2(out.contains(QStringLiteral("INSERT INTO \"app\".\"customer\" (\"id\", \"note\")")),
             qPrintable(out));
    // The apostrophe is doubled, not backslash-escaped: with
    // standard_conforming_strings on, a backslash is an ordinary character.
    QVERIFY2(out.contains(QStringLiteral("'it''s here'")), qPrintable(out));
    QVERIFY(out.endsWith(QStringLiteral(");\n")));
}

void TestResultExport::sqlWritesNullAsNullNotAsTheWord() {
    ExportOptions options;
    options.format = ExportFormat::SqlInsert;
    options.qualifiedTable = QStringLiteral("t");

    const QString out = exported(columnsNamed({QStringLiteral("a"), QStringLiteral("b")}),
                                 chunkOf({{std::nullopt, QString()}}, 2),
                                 options);
    // Unquoted NULL for null, and an empty *string* for the empty string.
    QVERIFY2(out.contains(QStringLiteral("VALUES (NULL, '')")), qPrintable(out));
}

void TestResultExport::severalChunksProduceOneDocument() {
    // Results arrive in chunks. A writer that treats each as its own document
    // produces a file with several JSON arrays in it.
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    ResultExporter exporter(buffer,
                            columnsNamed({QStringLiteral("id")}),
                            ExportOptions{.format = ExportFormat::Json,
                                          .delimiter = QLatin1Char(','),
                                          .includeHeader = true,
                                          .qualifiedTable = {},
                                          .columns = {}});

    QVERIFY(exporter.begin());
    QVERIFY(exporter.writeChunk(*chunkOf({{QStringLiteral("1")}}, 1)));
    QVERIFY(exporter.writeChunk(*chunkOf({{QStringLiteral("2")}, {QStringLiteral("3")}}, 1)));
    QVERIFY(exporter.end());
    QCOMPARE(exporter.rowsWritten(), quint64{3});

    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(buffer.data(), &error);
    QCOMPARE(error.error, QJsonParseError::NoError);
    QCOMPARE(document.array().size(), 3);
}

void TestResultExport::aFailedWriteIsReportedNotSwallowed() {
    // A full disk must produce a failed export, not a truncated file that
    // looks like it worked.
    QBuffer buffer;
    buffer.open(QIODevice::ReadOnly); // Not writable.

    ResultExporter exporter(buffer, columnsNamed({QStringLiteral("id")}), ExportOptions{});
    QVERIFY2(!exporter.begin(), "writing a header to a read-only device should have failed");
    QVERIFY(!exporter.error().isEmpty());
}

void TestResultExport::onlyTheChosenColumnsAreWritten() {
    // A grid showing forty columns when the user needs three. The chunk still
    // has every column, so the writers read through a mapping: narrowing the
    // column list alone would have them take position 1 of the output from
    // position 1 of the row, which is a different column.
    const QList<ColumnMeta> columns =
        columnsNamed({QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("note")});
    const ResultChunkPtr chunk =
        chunkOf({{QStringLiteral("1"), QStringLiteral("one"), QStringLiteral("first")},
                 {QStringLiteral("2"), QStringLiteral("two"), QStringLiteral("second")}},
                3);

    ExportOptions options;
    options.columns = {2, 0};
    // Written in the order asked for, not in the table's order: the user put
    // them in that order for a reason.
    QCOMPARE(exported(columns, chunk, options), QStringLiteral("note,id\nfirst,1\nsecond,2\n"));

    options.format = ExportFormat::Json;
    const QJsonDocument document =
        QJsonDocument::fromJson(exported(columns, chunk, options).toUtf8());
    const QJsonObject first = document.array().at(0).toObject();
    QCOMPARE(first.keys(), QStringList({QStringLiteral("id"), QStringLiteral("note")}));
    QCOMPARE(first.value(QStringLiteral("note")).toString(), QStringLiteral("first"));

    options.format = ExportFormat::SqlInsert;
    options.qualifiedTable = QStringLiteral("t");
    const QString sql = exported(columns, chunk, options);
    QVERIFY2(sql.contains(QStringLiteral("(\"note\", \"id\")")), qPrintable(sql));
    QVERIFY2(sql.contains(QStringLiteral("('first', '1')")), qPrintable(sql));

    // An index that is not a column is dropped rather than crashing or
    // writing a blank column nobody asked for.
    options.format = ExportFormat::Csv;
    options.columns = {0, 99};
    QCOMPARE(exported(columns, chunk, options), QStringLiteral("id\n1\n2\n"));
}

QTEST_GUILESS_MAIN(TestResultExport)
#include "tst_resultexport.moc"
