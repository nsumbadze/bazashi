// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading CSV.
//
// The cases here are the ones that separate a parser from a split(','): a
// comma inside a value, a quote inside a quoted value, a newline inside a
// quoted value, a byte order mark, and -- the one that decides whether an
// export can be re-imported at all -- NULL against the empty string.
//
// Malformed input has its own tests, because the failure that matters is not a
// crash. It is a file that parses into plausible-looking rows containing the
// wrong values, which then go into a table.

#include <QBuffer>
#include <QTest>

#include "core/csv/CsvReader.h"
#include "support/TestSupport.h"

using namespace bazashi::core;

namespace {

/// Every record in `text`, with NULL rendered as `~` so a test can write the
/// expectation on one line and still see which fields were null.
QStringList recordsOf(const QByteArray& text, char delimiter = ',', QString* error = nullptr) {
    QBuffer buffer;
    buffer.setData(text);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return {QStringLiteral("<<could not open>>")};
    }

    CsvReader reader(buffer, delimiter);
    QStringList records;
    CsvRow row;
    while (reader.next(row)) {
        QStringList fields;
        fields.reserve(row.fields.size());
        for (const auto& field : row.fields) {
            fields.append(field.has_value() ? QStringLiteral("[%1]").arg(*field)
                                            : QStringLiteral("~"));
        }
        records.append(fields.join(QLatin1Char('|')));
    }
    if (error != nullptr) {
        *error = reader.error();
    }
    return records;
}

} // namespace

class TestCsvReader : public QObject {
    Q_OBJECT

private slots:
    void plainRowsSplitOnTheDelimiter();
    void aQuotedValueMayContainTheDelimiter();
    void aDoubledQuoteIsOneQuote();
    void aQuotedValueMayContainANewline();
    void nullAndTheEmptyStringStayApart();
    void aTrailingNewlineIsNotAnExtraRow();
    void crlfEndsARecordAndIsNotPartOfTheValue();
    void aByteOrderMarkIsNotPartOfTheFirstName();
    void anotherDelimiterWorksAndTheCommaIsThenOrdinary();
    void aFileEndingInsideQuotesIsAnError();
    void textAfterAClosingQuoteIsAnError();
    void invalidUtf8IsAnErrorRatherThanAReplacementCharacter();
    void anImpossibleDelimiterIsRefusedUpFront();
    void theReportedLineSurvivesANewlineInsideAValue();
    void whatTheExporterWritesComesBackUnchanged();
    void aRecordHasToEndSomewhere_data();
    void aRecordHasToEndSomewhere();
    void aRecordWithinTheLimitsIsRead();
};

void TestCsvReader::plainRowsSplitOnTheDelimiter() {
    QCOMPARE(recordsOf("id,name\n1,one\n2,two\n"),
             QStringList({QStringLiteral("[id]|[name]"),
                          QStringLiteral("[1]|[one]"),
                          QStringLiteral("[2]|[two]")}));
}

void TestCsvReader::aQuotedValueMayContainTheDelimiter() {
    // The address column in every real export.
    QCOMPARE(recordsOf("a,b\n\"one, two\",three\n"),
             QStringList({QStringLiteral("[a]|[b]"), QStringLiteral("[one, two]|[three]")}));
}

void TestCsvReader::aDoubledQuoteIsOneQuote() {
    QCOMPARE(recordsOf("v\n\"say \"\"hi\"\"\"\n"),
             QStringList({QStringLiteral("[v]"), QStringLiteral("[say \"hi\"]")}));
}

void TestCsvReader::aQuotedValueMayContainANewline() {
    QCOMPARE(recordsOf("v,w\n\"first\nsecond\",x\n"),
             QStringList({QStringLiteral("[v]|[w]"), QStringLiteral("[first\nsecond]|[x]")}));
}

void TestCsvReader::nullAndTheEmptyStringStayApart() {
    // The distinction the whole round trip hinges on, and the same convention
    // PostgreSQL's COPY CSV uses: bare is NULL, "" is the empty string.
    QCOMPARE(recordsOf("a,b,c\n,\"\",x\n"),
             QStringList({QStringLiteral("[a]|[b]|[c]"), QStringLiteral("~|[]|[x]")}));
}

void TestCsvReader::aTrailingNewlineIsNotAnExtraRow() {
    // Files end with a newline. A parser that reads one more record after it
    // inserts an empty row into the table on every single import.
    QCOMPARE(recordsOf("a\n1\n").size(), 2);
    QCOMPARE(recordsOf("a\n1").size(), 2);
}

void TestCsvReader::crlfEndsARecordAndIsNotPartOfTheValue() {
    // A file written on Windows must not import every last column with a
    // trailing carriage return -- which then fails to match anything.
    QCOMPARE(recordsOf("a,b\r\n1,2\r\n"),
             QStringList({QStringLiteral("[a]|[b]"), QStringLiteral("[1]|[2]")}));
}

void TestCsvReader::aByteOrderMarkIsNotPartOfTheFirstName() {
    const QStringList records = recordsOf(QByteArray("\xEF\xBB\xBF") + "id,name\n1,one\n");
    QCOMPARE(records.at(0), QStringLiteral("[id]|[name]"));
}

void TestCsvReader::anotherDelimiterWorksAndTheCommaIsThenOrdinary() {
    QCOMPARE(recordsOf("a\tb\n1,5\t2\n", '\t'),
             QStringList({QStringLiteral("[a]|[b]"), QStringLiteral("[1,5]|[2]")}));
}

void TestCsvReader::aFileEndingInsideQuotesIsAnError() {
    QString error;
    const QStringList records = recordsOf("a\n\"unterminated\n", ',', &error);
    QCOMPARE(records.size(), 1);
    QVERIFY2(!error.isEmpty(), "a truncated file must be an error, not a shorter table");
    QVERIFY2(error.contains(QStringLiteral("quoted")), qPrintable(error));
}

void TestCsvReader::textAfterAClosingQuoteIsAnError() {
    // "a"b is not a value. Guessing at one -- ab, or a, or b -- writes
    // something the file never said into a table.
    QString error;
    const QStringList records = recordsOf("v\n\"a\"b\n", ',', &error);
    QCOMPARE(records.size(), 1);
    QVERIFY2(!error.isEmpty(), "text after a closing quote must be refused");
}

void TestCsvReader::invalidUtf8IsAnErrorRatherThanAReplacementCharacter() {
    QString error;
    const QStringList records = recordsOf(QByteArray("v\nca") + '\xFF' + "e\n", ',', &error);
    QCOMPARE(records.size(), 1);
    // U+FFFD written into a table is a value nobody typed, and it cannot be
    // told apart from one that was really in the file.
    QVERIFY2(!error.isEmpty(), "invalid UTF-8 must be refused, not replaced");
    QVERIFY2(error.contains(QStringLiteral("UTF-8")), qPrintable(error));
}

void TestCsvReader::anImpossibleDelimiterIsRefusedUpFront() {
    QString error;
    const QStringList records = recordsOf("a,b\n", '"', &error);
    QVERIFY(records.isEmpty());
    QVERIFY(!error.isEmpty());
}

void TestCsvReader::theReportedLineSurvivesANewlineInsideAValue() {
    // The line number is what an error message sends the user to. In a file of
    // a million rows, one that counts records instead of lines sends them to
    // the wrong place as soon as any value contains a newline.
    QBuffer buffer;
    buffer.setData("id,note\n1,\"two\nlines\"\n3,plain\n");
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    CsvReader reader(buffer, ',');
    CsvRow row;
    QVERIFY(reader.next(row));
    QCOMPARE(row.line, qint64{1});
    QVERIFY(reader.next(row));
    QCOMPARE(row.line, qint64{2});
    QVERIFY(reader.next(row));
    QCOMPARE(row.line, qint64{4});
}

void TestCsvReader::whatTheExporterWritesComesBackUnchanged() {
    // tst_resultexport pins the writing side against these exact bytes. If the
    // two ever disagree, an export of this application is not importable by
    // it, which is the one thing a pair of formats has to get right.
    QCOMPARE(recordsOf("v\nplain\n\"has,comma\"\n\"has\"\"quote\"\n\"has\nnewline\"\n"),
             QStringList({QStringLiteral("[v]"),
                          QStringLiteral("[plain]"),
                          QStringLiteral("[has,comma]"),
                          QStringLiteral("[has\"quote]"),
                          QStringLiteral("[has\nnewline]")}));

    QCOMPARE(recordsOf("a,b\n,\"\"\n"),
             QStringList({QStringLiteral("[a]|[b]"), QStringLiteral("~|[]")}));
}

void TestCsvReader::aRecordHasToEndSomewhere_data() {
    QTest::addColumn<QByteArray>("record");
    QTest::newRow("a quote never closed") << QByteArray("\"") + QByteArray(5000, 'x');
    QTest::newRow("doubled quotes") << QByteArray("\"") + QByteArray(5000, '"');
    QTest::newRow("no line break") << QByteArray(5000, 'x');
    QTest::newRow("many values") << QByteArray(90, 'x').append(',').repeated(50);
    QTest::newRow("only commas") << QByteArray(5000, ',');
}

void TestCsvReader::aRecordHasToEndSomewhere() {
    QFETCH(const QByteArray, record);
    QByteArray bytes = "a,b\n" + record;
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    CsvReader reader(buffer, ',', {.fieldBytes = 100, .recordBytes = 1000});
    CsvRow row;
    QVERIFY(reader.next(row));
    QVERIFY(!reader.next(row));
    QVERIFY2(reader.error().contains(QStringLiteral("line 2")), qPrintable(reader.error()));
    // And not because the file ended: the reader has to give up before that.
    QVERIFY2(!reader.error().contains(QStringLiteral("file ends")), qPrintable(reader.error()));
    QVERIFY(row.fields.isEmpty());
}

void TestCsvReader::aRecordWithinTheLimitsIsRead() {
    // The limit is per record: a file of many is not one large one.
    QByteArray bytes = (QByteArray(100, 'x') + ",\"" + QByteArray(100, 'y') + "\"\n").repeated(50);
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    CsvReader reader(buffer, ',', {.fieldBytes = 100, .recordBytes = 1000});
    CsvRow row;
    int rows = 0;
    while (reader.next(row)) {
        ++rows;
    }
    QVERIFY2(!reader.hasError(), qPrintable(reader.error()));
    QCOMPARE(rows, 50);
}

QTEST_GUILESS_MAIN(TestCsvReader)
#include "tst_csvreader.moc"
