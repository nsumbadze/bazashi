// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which files may be handed to psql.
//
// psql runs a program when a script says `\!`, so a dump from somebody else is
// a program from somebody else. Every refusal here is a file in which psql
// would find a command; most are written so that a scanner reading SQL a
// little differently from psql would think the command was inside a string.

#include <QBuffer>
#include <QTest>

#include "core/sql/PsqlScan.h"
#include "support/TestSupport.h"

using bazashi::core::sql::PsqlRefusal;
using bazashi::core::sql::PsqlScan;
using bazashi::core::sql::refusalError;
using bazashi::core::sql::scanForPsqlCommands;
using Reason = PsqlRefusal::Reason;

namespace {

PsqlScan scan(QByteArray sql) {
    QBuffer buffer(&sql);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return {.refusal = {}, .readError = buffer.errorString()};
    }
    return scanForPsqlCommands(buffer);
}

/// Hands out a few bytes at a time, so every token crosses a read.
class TrickleDevice : public QIODevice {
public:
    explicit TrickleDevice(QByteArray data)
        : m_data(std::move(data)) {
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }

protected:
    qint64 readData(char* target, qint64 size) override {
        const qint64 count = std::min({size, qint64{3}, qint64{m_data.size()} - m_at});
        std::copy_n(m_data.constData() + m_at, count, target);
        m_at += count;
        return count;
    }
    qint64 writeData(const char*, qint64) override { return -1; }

private:
    QByteArray m_data;
    qint64 m_at = 0;
};

const QByteArray kDump = R"SQL(--
-- PostgreSQL database dump
--

\restrict 8fJq2LmZ0aB

-- Dumped by pg_dump version 18.1

SET standard_conforming_strings = on;
SELECT pg_catalog.set_config('search_path', '', false);

CREATE FUNCTION app.f() RETURNS text LANGUAGE plpgsql AS $_$
BEGIN
  RETURN 'a\nb' || $1; -- \! not a command in here
END;
$_$;

CREATE FUNCTION app.g(n integer) RETURNS integer LANGUAGE sql
    BEGIN ATOMIC
 SELECT CASE WHEN n > 0 THEN 1 ELSE 0 END;
 SELECT 2;
END;

COMMENT ON FUNCTION app.f() IS 'it''s E''\\quoted';

COPY app.paths (id, path) FROM stdin;
1	C:\\temp\\x
2	\N
\\! 3	it's "quoted" $$
\.


COPY app.empty (id) FROM stdin;
\.

ALTER TABLE ONLY app.paths ADD CONSTRAINT p CHECK ((path ~ '^\w:\\'::text));

\unrestrict 8fJq2LmZ0aB

)SQL";

} // namespace

class TestPsqlScan : public QObject {
    Q_OBJECT

private slots:
    void anOrdinaryDumpPasses();
    void theReadSizeDoesNotMatter();
    void aCommandIsFoundWhereverPsqlWouldFindIt_data();
    void aCommandIsFoundWhereverPsqlWouldFindIt();
    void aBackslashThatIsOnlyDataPasses_data();
    void aBackslashThatIsOnlyDataPasses();
    void onlyTheExactRestrictFormIsLetThrough_data();
    void onlyTheExactRestrictFormIsLetThrough();
    void theRefusalNamesTheLineAndTheCommand();
    void cancellingStopsTheScan();
};

void TestPsqlScan::anOrdinaryDumpPasses() {
    const PsqlScan result = scan(kDump);
    QVERIFY2(result.ok(),
             result.refusal ? qPrintable(refusalError(*result.refusal).message()) : "read error");
}

void TestPsqlScan::theReadSizeDoesNotMatter() {
    TrickleDevice clean(kDump);
    QVERIFY(scanForPsqlCommands(clean).ok());

    TrickleDevice hostile(kDump + "\n\\! id\n");
    const PsqlScan result = scanForPsqlCommands(hostile);
    QVERIFY(result.refusal.has_value());
    QCOMPARE(result.refusal->what, QByteArray("\\!"));
}

void TestPsqlScan::aCommandIsFoundWhereverPsqlWouldFindIt_data() {
    QTest::addColumn<QByteArray>("sql");

    QTest::newRow("on its own line") << QByteArray("SELECT 1;\n\\! id\n");
    QTest::newRow("in the middle of a statement") << QByteArray("SELECT 1 \\! id\n");
    QTest::newRow("no trailing newline") << QByteArray("\\! id");
    QTest::newRow("copy") << QByteArray("\\copy t from program 'id'\n");
    QTest::newRow("gexec") << QByteArray("SELECT 'x' \\gexec\n");
    QTest::newRow("combined statement") << QByteArray("SELECT 1\\; SELECT 2;\n");

    QTest::newRow("after the COPY data") << QByteArray("COPY t FROM stdin;\n1\n\\.\n\\! id\n");
    QTest::newRow("on the COPY line") << QByteArray("COPY t FROM stdin; \\! id\n1\n\\.\n");
    QTest::newRow("on the COPY line, hidden behind a quote")
        << QByteArray("COPY t FROM stdin; SELECT '\n1\n\\.\n' \\! id\n");
    // None of these makes psql wait for data, so the next line is a command.
    QTest::newRow("COPY from a subquery's stdin")
        << QByteArray("COPY (SELECT a FROM stdin) TO '/dev/null';\n\\! id\n");
    QTest::newRow("COPY TO") << QByteArray("COPY t TO '/dev/null';\n\\! id\n");
    QTest::newRow("SELECT FROM stdin") << QByteArray("SELECT * FROM stdin;\n\\! id\n");
    QTest::newRow("a quoted copy") << QByteArray("SELECT 'COPY t FROM stdin;';\n\\! id\n");
    QTest::newRow("COPY inside a function body")
        << QByteArray("CREATE FUNCTION f() RETURNS int BEGIN ATOMIC SELECT 1;\n"
                      "COPY t FROM stdin;\n\\! id\n\\.\nEND;\n");
    QTest::newRow("COPY inside parentheses")
        << QByteArray("SELECT (1;\nCOPY t FROM stdin;\n\\! id\n");
    QTest::newRow("a terminator with a space is data, the next is not")
        << QByteArray("COPY t FROM stdin;\n\\. \n\\.\n\\! id\n");

    QTest::newRow("stdin is a column in the condition")
        << QByteArray("COPY t FROM '/dev/null' WHERE a IS DISTINCT FROM stdin;\n\\! id\n");
    // psql pastes the value in and reads it as script, commands included, and
    // some of the values are the server's words.
    QTest::newRow("a built-in variable") << QByteArray("SELECT 1 :SERVER_VERSION_NAME ;\n");

    // Read one way the quote closes before the command, read the other after.
    QTest::newRow("backslash-quote, conforming off") << QByteArray("SELECT '\\'' \\! id '\n");
    QTest::newRow("backslash-quote, conforming on") << QByteArray("SELECT '\\' \\! id '\n");
    QTest::newRow("three backslashes") << QByteArray("SELECT '\\\\\\'' \\! id '\n");
    QTest::newRow("continued E string") << QByteArray("SELECT E'a'\n'\\'' \\! id '\n");
    QTest::newRow("E at the end of a name") << QByteArray("SELECT fooE'\\' \\! id '\n");
    QTest::newRow("E after a psql variable") << QByteArray("SELECT :E'\\' \\! id '\n");
    QTest::newRow("E after a number") << QByteArray("SELECT 1E'\\' \\! id '\n");
    QTest::newRow("a double-byte character ending in a backslash")
        << QByteArray("SELECT E'\x83\\' \\! id '\n");
    QTest::newRow("the same, two backslashes") << QByteArray("SELECT '\x83\\\\' \\! id '\n");

    QTest::newRow("dollar in a name is not a quote") << QByteArray("SELECT a$$ \\! id\n$$;\n");
    QTest::newRow("dollar after a psql variable") << QByteArray("SELECT :a$$ ' $$ \\! id '\n");
    QTest::newRow("dollar after a hexadecimal number")
        << QByteArray("SELECT 0x1$$ ' $$ \\! id '\n");
    QTest::newRow("a different tag does not close")
        << QByteArray("SELECT $a$ $b$ ' $a$ \\! id '\n");
    QTest::newRow("a tag cannot start with a digit") << QByteArray("SELECT $1$ \\! id $1$\n");

    QTest::newRow("a comment ends at a carriage return") << QByteArray("-- note\r\\! id\n");
    QTest::newRow("nested comments") << QByteArray("/* /* */ ' */ \\! id --'\n");
    QTest::newRow("a comment opener inside a line comment") << QByteArray("-- /*\n\\! id\n--*/\n");
    QTest::newRow("a quote in a quoted name") << QByteArray("SELECT \"'\" \\! id --'\n");
    QTest::newRow("a backslash in a quoted name") << QByteArray("SELECT \"\\\" \\! id --\"\n");
    QTest::newRow("a doubled quote") << QByteArray("SELECT 'it''s' \\! id --'\n");

    QTest::newRow("a NUL drops the rest of the line")
        << QByteArray("SELECT 'a\0'; SELECT '\n\\! id\n'", 29);
}

void TestPsqlScan::aCommandIsFoundWhereverPsqlWouldFindIt() {
    QFETCH(const QByteArray, sql);
    const PsqlScan result = scan(sql);
    QVERIFY2(result.refusal.has_value(), sql.constData());
    QVERIFY(!refusalError(*result.refusal).nextAction().isEmpty());
}

void TestPsqlScan::aBackslashThatIsOnlyDataPasses_data() {
    QTest::addColumn<QByteArray>("sql");
    QTest::newRow("in a string") << QByteArray("SELECT 'C:\\temp \\! id';\n");
    QTest::newRow("in an E string") << QByteArray("SELECT E'it\\'s \\! id';\n");
    QTest::newRow("a doubled backslash before the quote") << QByteArray("SELECT 'C:\\\\';\n");
    QTest::newRow("in a name") << QByteArray("SELECT \"a\\b\";\n");
    QTest::newRow("in a dollar quote") << QByteArray("DO $x$ \\! $$ \\! $x$;\n");
    QTest::newRow("in comments") << QByteArray("-- \\! id\n/* \\! id */ SELECT 1;\n");
    QTest::newRow("in COPY data") << QByteArray("copy t (a) from STDIN with (format csv);\n"
                                                "\\! id\n\\.\nSELECT 1;\n");
    QTest::newRow("COPY data with Windows line ends")
        << QByteArray("COPY t FROM stdin;\r\n\\N\r\n\\.\r\nSELECT 1;\r\n");
    QTest::newRow("COPY data that runs to the end") << QByteArray("COPY t FROM stdin;\n\\N\n");
    QTest::newRow("after a cast") << QByteArray("SELECT a::E'x\\'y';\n");
    QTest::newRow("array slices") << QByteArray("SELECT a[1:n], a[lo:hi], a[1:N];\n");
    QTest::newRow("a byte order mark") << QByteArray("\xEF\xBB\xBF"
                                                     "COPY t FROM stdin;\n\\N\n\\.\n");
    QTest::newRow("accented text") << QByteArray("SELECT 'caf\xC3\xA9 \\d', E'\xC3\xA9\\n';\n");
    QTest::newRow("empty") << QByteArray();
}

void TestPsqlScan::aBackslashThatIsOnlyDataPasses() {
    QFETCH(const QByteArray, sql);
    const PsqlScan result = scan(sql);
    QVERIFY2(result.ok(),
             result.refusal ? qPrintable(refusalError(*result.refusal).message()) : "read error");
}

void TestPsqlScan::onlyTheExactRestrictFormIsLetThrough_data() {
    QTest::addColumn<QByteArray>("sql");
    QTest::newRow("no key") << QByteArray("\\restrict\n");
    QTest::newRow("a backquoted key") << QByteArray("\\restrict `id`\n");
    QTest::newRow("a second command") << QByteArray("\\restrict abc \\! id\n");
    QTest::newRow("a command against the key") << QByteArray("\\restrict abc\\! id\n");
    QTest::newRow("a variable") << QByteArray("\\restrict :x\n");
    QTest::newRow("inside a statement") << QByteArray("SELECT 1\n\\restrict abc\n");
    QTest::newRow("a longer name") << QByteArray("\\restricted abc\n");
}

void TestPsqlScan::onlyTheExactRestrictFormIsLetThrough() {
    QFETCH(const QByteArray, sql);
    const PsqlScan result = scan(sql);
    QVERIFY(result.refusal.has_value());
    QCOMPARE(result.refusal->reason, Reason::MetaCommand);
}

void TestPsqlScan::theRefusalNamesTheLineAndTheCommand() {
    const PsqlScan result = scan("SELECT 1;\n\n  \\connect other\n");
    QVERIFY(result.refusal.has_value());
    QCOMPARE(result.refusal->line, 3);
    QCOMPARE(result.refusal->what, QByteArray("\\connect"));
    const QString message = refusalError(*result.refusal).message();
    QVERIFY2(message.contains(QStringLiteral("3")), qPrintable(message));
    QVERIFY2(message.contains(QStringLiteral("\\connect")), qPrintable(message));
}

void TestPsqlScan::cancellingStopsTheScan() {
    QByteArray sql("SELECT 1;\n");
    QBuffer buffer(&sql);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    const std::atomic<bool> cancel = true;
    const PsqlScan result = scanForPsqlCommands(buffer, &cancel);
    QVERIFY(result.cancelled);
    QVERIFY2(!result.ok(), "an unfinished scan must not read as a clean one");
}

QTEST_GUILESS_MAIN(TestPsqlScan)
#include "tst_psqlscan.moc"
