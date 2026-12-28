// SPDX-License-Identifier: GPL-3.0-or-later
//
// The streaming splitter is checked two ways. Against the editor's splitter,
// which is the oracle for *where statements end*: every input is cut at every
// possible byte, and the answer may not change. And on its own, for what only a
// file runner needs: refusals with the right line, unterminated input, bounded
// memory.

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTest>

#include <vector>

#include "core/sql/ScriptSplitter.h"
#include "core/sql/Splitter.h"

using namespace bazashi::core::sql;
using Reason = ScriptRefusal::Reason;

namespace {

struct Outcome {
    QList<QByteArray> texts;
    // Not a QList: comparing two empty ones hands memcmp null pointers in
    // Qt 6.4, which the sanitizers reject.
    std::vector<qint64> lines;
    std::optional<ScriptRefusal> refusal;

    bool operator==(const Outcome& other) const {
        const bool sameRefusal = refusal.has_value() == other.refusal.has_value() &&
                                 (!refusal || (refusal->reason == other.refusal->reason &&
                                               refusal->line == other.refusal->line &&
                                               refusal->what == other.refusal->what));
        return texts == other.texts && lines == other.lines && sameRefusal;
    }
};

void drain(ScriptSplitter& splitter, Outcome& outcome) {
    while (std::optional<ScriptStatement> statement = splitter.next()) {
        outcome.texts.append(statement->text);
        outcome.lines.push_back(statement->firstLine);
    }
}

/// Feeds `input` in pieces at the given cut points.
Outcome runWithCuts(const QByteArray& input, const QList<qsizetype>& cuts) {
    ScriptSplitter splitter;
    Outcome outcome;
    qsizetype from = 0;
    for (qsizetype cut : cuts) {
        splitter.feed(QByteArrayView(input.constData() + from, cut - from));
        drain(splitter, outcome);
        from = cut;
    }
    splitter.feed(QByteArrayView(input.constData() + from, input.size() - from));
    drain(splitter, outcome);
    splitter.finish();
    drain(splitter, outcome);
    outcome.refusal = splitter.refusal();
    return outcome;
}

Outcome runWhole(const QByteArray& input) {
    return runWithCuts(input, {});
}

Outcome runBytewise(const QByteArray& input) {
    QList<qsizetype> cuts;
    for (qsizetype i = 1; i < input.size(); ++i) {
        cuts.append(i);
    }
    return runWithCuts(input, cuts);
}

/// Two runs agree when they split alike, or, when the input is refused, when
/// they refuse alike. Statements split before a refusal may legitimately have
/// been taken already, depending on where the chunks fell; none come after it.
bool agree(const Outcome& a, const Outcome& b) {
    if (a.refusal || b.refusal) {
        Outcome left = a;
        Outcome right = b;
        left.texts.clear();
        left.lines.clear();
        right.texts.clear();
        right.lines.clear();
        return left == right;
    }
    return a == b;
}

/// The same input cut once at every position, and fed a byte at a time, must
/// give the same answer as fed whole. Returns that answer.
Outcome runEverywhere(const QByteArray& input) {
    const Outcome whole = runWhole(input);
    for (qsizetype cut = 0; cut <= input.size(); ++cut) {
        if (!agree(runWithCuts(input, {cut}), whole)) {
            qWarning("differs when cut at byte %lld of %s",
                     static_cast<long long>(cut),
                     input.constData());
            return {};
        }
    }
    if (!agree(runBytewise(input), whole)) {
        qWarning("differs when fed a byte at a time: %s", input.constData());
        return {};
    }
    return whole;
}

/// What the editor splitter says about the same text.
Outcome oracle(const QByteArray& input) {
    const QString text = QString::fromUtf8(input);
    Outcome outcome;
    for (const Statement& statement : split(text)) {
        outcome.texts.append(statement.view(text).toUtf8());
        outcome.lines.push_back(statement.firstLineOneBased);
    }
    return outcome;
}

std::optional<ScriptRefusal> refusalOf(const QByteArray& input) {
    return runEverywhere(input).refusal;
}

/// Every case from tst_splitter that is complete SQL, plus the cases that
/// matter at chunk borders. Unterminated input is not here: the editor
/// splitter forgives it and a file runner must not.
const QList<QByteArray>& corpus() {
    static const QList<QByteArray> cases = {
        "",
        "   \n\t  ",
        "-- just a comment",
        ";;;",
        "SELECT 1",
        "SELECT 1;",
        "SELECT 1;\n\n",
        "SELECT 'a;b'",
        "SELECT 'it''s; fine'",
        "SELECT E'a\\';b'",
        "SELECT 'a\\';SELECT 2",
        "SELECT CASE'a\\';SELECT 2",
        "SELECT * FROM \"odd;name\"",
        "SELECT \"a\"\";b\"",
        "SELECT 1 -- a; comment\n, 2;\nSELECT 3",
        "SELECT /* outer /* inner; */ still comment; */ 1",
        "CREATE FUNCTION f() RETURNS int AS $$\nBEGIN\n  RAISE NOTICE 'hi';\n  RETURN 1;\nEND;\n$$ "
        "LANGUAGE plpgsql;\nSELECT f()",
        "SELECT $body$ a $$ b; c $body$; SELECT 2",
        "SELECT $1; SELECT 2",
        "SELECT a$b$; SELECT 2; SELECT $b$ x $b$",
        "SELECT 1;\n\n\nSELECT\n  2;\nSELECT 3",
        // Chunk-border material.
        "SELECT $a$ $ab$ $a $a$; SELECT 2",
        "SELECT /*/ x; */ 1; /**/ SELECT 2; /* ** / */ SELECT 3",
        "/* a /* b /* c; */ d; */ e; */ SELECT 1; SELECT 2",
        "SELECT e'\\\\'; SELECT E'\\'';SELECT 3",
        "SELECT ''''; SELECT '';SELECT 3",
        "SELECT 1 - -1; SELECT 2/2; SELECT 3 --x\n;",
        "-x; /y; - - 1",
        "SELECT 1;\r\nSELECT 2;\r\n\r\nSELECT 3",
        "  -- lead\n  /* lead */\n  SELECT 1;",
        "INSERT INTO t VALUES (';', '--', '/*', '$$', E'\\';');",
        // Multibyte UTF-8: two, three and four bytes, in strings, names and tags.
        "SELECT 'ä€😀;'; SELECT \"名;前\"; SELECT ä€😀",
        "SELECT $ä$ x; $ä$; SELECT $日本$ ; $日本$; SELECT 2",
        "-- ünïcödé; comment\nSELECT 'ü'; /* 😀; */ SELECT 2",
    };
    return cases;
}

QByteArray generatedScript(qsizetype targetBytes, qsizetype& statements, qint64& lastLine) {
    QByteArray script;
    script.reserve(targetBytes + 4096);
    statements = 0;
    lastLine = 1;
    qint64 line = 1;
    while (script.size() < targetBytes) {
        const qsizetype n = statements;
        if (n % 1000 == 999) {
            script +=
                "CREATE FUNCTION f" + QByteArray::number(n) +
                "() RETURNS int AS $fn$\nBEGIN\n  RETURN 1; -- ;\nEND;\n$fn$ LANGUAGE plpgsql;\n";
            lastLine = line;
            line += 5;
        } else {
            script += "INSERT INTO app.item (id, label, note) VALUES (" + QByteArray::number(n) +
                      ", 'it''s ä;" + QByteArray::number(n) + "', E'line\\n'); /* c; */\n";
            lastLine = line;
            line += 1;
        }
        ++statements;
    }
    return script;
}

} // namespace

class TestScriptSplitter : public QObject {
    Q_OBJECT

private slots:
    void agreesWithTheEditorSplitterAtEveryCut_data();
    void agreesWithTheEditorSplitterAtEveryCut();
    void agreesWithTheEditorSplitterOnGeneratedScripts();
    void multibyteCharactersSurviveEveryCutByteForByte();
    void everyNonAsciiByteIsAnIdentifierCharacterAsInPostgres();
    void byteOffsetsPointAtTheFirstToken();
    void byteOrderMarkIsStripped();
    void aPartialByteOrderMarkIsOrdinaryInput();

    void transactionControlIsRefusedWithItsLine_data();
    void transactionControlIsRefusedWithItsLine();
    void transactionWordsElsewhereAreNotRefused_data();
    void transactionWordsElsewhereAreNotRefused();
    void statementsNeedingTheirOwnTransactionAreRefused_data();
    void statementsNeedingTheirOwnTransactionAreRefused();
    void transactionSafeLookAlikesAreNotRefused_data();
    void transactionSafeLookAlikesAreNotRefused();
    void aNulByteInAStatementIsRefusedWithItsLine_data();
    void aNulByteInAStatementIsRefusedWithItsLine();
    void metaCommandsAreRefusedWithTheirLine_data();
    void metaCommandsAreRefusedWithTheirLine();
    void backslashesInsideQuotesAndCommentsAreNotRefused();
    void aRefusalLateInTheFileWithholdsEverything();

    void unterminatedInputIsRefusedWithTheOpeningLine_data();
    void unterminatedInputIsRefusedWithTheOpeningLine();
    void anOversizedStatementIsRefused();
    void anOversizedStatementOutsideAQuoteIsRefused();
    void aStatementJustUnderTheLimitIsAccepted();

    void errorPositionsNameTheFileLine_data();
    void errorPositionsNameTheFileLine();
    void memoryStaysBoundedByOneStatement();
};

void TestScriptSplitter::agreesWithTheEditorSplitterAtEveryCut_data() {
    QTest::addColumn<QByteArray>("input");
    for (const QByteArray& input : corpus()) {
        QTest::newRow(input.left(40).replace('\n', ' ').replace('\r', ' ').constData()) << input;
    }
}

void TestScriptSplitter::agreesWithTheEditorSplitterAtEveryCut() {
    QFETCH(QByteArray, input);
    const Outcome actual = runEverywhere(input);
    QVERIFY2(!actual.refusal, actual.refusal ? actual.refusal->what.constData() : "");
    const Outcome expected = oracle(input);
    QCOMPARE(actual.texts, expected.texts);
    QCOMPARE(actual.lines, expected.lines);
}

void TestScriptSplitter::agreesWithTheEditorSplitterOnGeneratedScripts() {
    // Random concatenations find the interactions nobody writes by hand: an E
    // that becomes a prefix, a $ that ends up after a name, a quote that
    // doubles with its neighbour. Seeded, so a failure reproduces.
    static const QList<QByteArray> pieces = {
        "SELECT ",
        "1",
        ";",
        " ",
        "\n",
        "'a;b'",
        "'it''s'",
        "E'x\\'y'",
        "e",
        "\"q;\"",
        "$$ ; $$",
        "$t$ $$ ; $t$",
        "$1",
        "a$b$",
        "-- c;\n",
        "/* x; /* y */ ; */",
        "-",
        "/",
        "*",
        "ä",
        "日本",
        "(",
        ")",
        ",",
        "UPDATE t SET x = 2",
        "\r\n",
    };
    QRandomGenerator random(20261216);
    int compared = 0;
    for (int round = 0; round < 400; ++round) {
        QByteArray input;
        const int count = 1 + random.bounded(24);
        for (int i = 0; i < count; ++i) {
            input += pieces.at(random.bounded(static_cast<int>(pieces.size())));
        }
        const Outcome actual = runWhole(input);
        if (actual.refusal) {
            // Concatenation can leave a quote open or a backslash outside one,
            // which the editor splitter forgives. Those are not comparable.
            continue;
        }
        QCOMPARE(runBytewise(input), actual);
        const Outcome expected = oracle(input);
        QVERIFY2(actual.texts == expected.texts && actual.lines == expected.lines,
                 input.constData());
        ++compared;
    }
    // A test that skips everything passes vacuously.
    QVERIFY2(compared > 200, QByteArray::number(compared).constData());
}

void TestScriptSplitter::multibyteCharactersSurviveEveryCutByteForByte() {
    const QByteArray statement = "SELECT 'ä€😀', \"名前\", $ü$ 😀 $ü$, ñame";
    QCOMPARE(statement.size(), 51); // 2-, 3- and 4-byte characters are all in there
    const QByteArray input = "\n" + statement + ";\n";
    const Outcome outcome = runEverywhere(input);
    QCOMPARE(outcome.texts, QList<QByteArray>{statement});
    QCOMPARE(outcome.lines, std::vector<qint64>{2});
}

void TestScriptSplitter::everyNonAsciiByteIsAnIdentifierCharacterAsInPostgres() {
    // PostgreSQL's lexer counts every byte >= 0x80 as part of a name, so `a€$b$`
    // is one identifier and `😀e'x'` has no E prefix. The editor splitter asks
    // QChar, which calls € a symbol and sees half a surrogate pair -- this is
    // where the two deliberately differ, so it is pinned here rather than in
    // the agreement corpus.
    QCOMPARE(runEverywhere("SELECT a€$b$; SELECT 2").texts,
             (QList<QByteArray>{"SELECT a€$b$", "SELECT 2"}));
    QCOMPARE(runEverywhere("SELECT 😀e'\\'; SELECT 2").texts,
             (QList<QByteArray>{"SELECT 😀e'\\'", "SELECT 2"}));
}

void TestScriptSplitter::byteOffsetsPointAtTheFirstToken() {
    const QByteArray input = "-- x\nSELECT 1;\n  /* y */ -1;";
    ScriptSplitter splitter;
    splitter.feed(input);
    splitter.finish();
    const std::optional<ScriptStatement> first = splitter.next();
    const std::optional<ScriptStatement> second = splitter.next();
    QVERIFY(first && second);
    QCOMPARE(first->byteOffset, input.indexOf("SELECT"));
    QCOMPARE(first->ordinal, 1);
    QCOMPARE(second->text, QByteArray("-1"));
    QCOMPARE(second->byteOffset, input.indexOf("-1"));
    QCOMPARE(second->firstLine, 3);
    QCOMPARE(second->ordinal, 2);
}

void TestScriptSplitter::byteOrderMarkIsStripped() {
    const QByteArray input = "\xEF\xBB\xBFSELECT 1;\nSELECT 2";
    const Outcome outcome = runEverywhere(input);
    QCOMPARE(outcome.texts, (QList<QByteArray>{"SELECT 1", "SELECT 2"}));

    ScriptSplitter splitter;
    splitter.feed(input);
    splitter.finish();
    QCOMPARE(splitter.next()->byteOffset, 3); // offsets still count the file's bytes
}

void TestScriptSplitter::aPartialByteOrderMarkIsOrdinaryInput() {
    // Two bytes of a BOM followed by something else are not a BOM; they are
    // the start of the first statement and must not be dropped.
    const QByteArray input = "\xEF\xBBx;";
    const Outcome outcome = runEverywhere(input);
    QCOMPARE(outcome.texts, QList<QByteArray>{"\xEF\xBBx"});
    QCOMPARE(runEverywhere("\xEF\xBB").texts, QList<QByteArray>{"\xEF\xBB"});
}

void TestScriptSplitter::transactionControlIsRefusedWithItsLine_data() {
    QTest::addColumn<QByteArray>("input");
    QTest::addColumn<qint64>("line");
    QTest::addColumn<QByteArray>("what");

    // Five lines before the keyword, so it is on line 6.
    const QByteArray before = "SELECT 1;\n-- why\n/* a\n comment */\n\n";
    QTest::newRow("BEGIN") << before + "BEGIN;" << qint64{6} << QByteArray("BEGIN");
    QTest::newRow("lower case") << before + "begin;" << qint64{6} << QByteArray("BEGIN");
    QTest::newRow("comment first")
        << before + "/* x */ Commit" << qint64{6} << QByteArray("COMMIT");
    QTest::newRow("BEGIN ISOLATION")
        << before + "BEGIN ISOLATION LEVEL SERIALIZABLE;" << qint64{6} << QByteArray("BEGIN");
    QTest::newRow("START TRANSACTION") << before + "START\n  TRANSACTION READ WRITE;" << qint64{6}
                                       << QByteArray("START TRANSACTION");
    QTest::newRow("COMMIT AND CHAIN")
        << before + "COMMIT AND CHAIN;" << qint64{6} << QByteArray("COMMIT");
    QTest::newRow("COMMIT PREPARED")
        << before + "COMMIT PREPARED 'x';" << qint64{6} << QByteArray("COMMIT");
    QTest::newRow("END") << before + "END;" << qint64{6} << QByteArray("END");
    QTest::newRow("ABORT") << before + "ABORT;" << qint64{6} << QByteArray("ABORT");
    QTest::newRow("ROLLBACK") << before + "ROLLBACK;" << qint64{6} << QByteArray("ROLLBACK");
    QTest::newRow("ROLLBACK WORK")
        << before + "ROLLBACK WORK;" << qint64{6} << QByteArray("ROLLBACK");
    QTest::newRow("ROLLBACK PREPARED")
        << before + "ROLLBACK PREPARED 'x';" << qint64{6} << QByteArray("ROLLBACK");
    QTest::newRow("PREPARE TRANSACTION")
        << before + "PREPARE TRANSACTION 'x';" << qint64{6} << QByteArray("PREPARE TRANSACTION");
    QTest::newRow("no semicolon at the end")
        << QByteArray("SELECT 1;\nCOMMIT") << qint64{2} << QByteArray("COMMIT");
}

void TestScriptSplitter::transactionControlIsRefusedWithItsLine() {
    QFETCH(QByteArray, input);
    QFETCH(qint64, line);
    QFETCH(QByteArray, what);
    const std::optional<ScriptRefusal> refusal = refusalOf(input);
    QVERIFY(refusal.has_value());
    QCOMPARE(refusal->reason, Reason::TransactionControl);
    QCOMPARE(refusal->line, line);
    QCOMPARE(refusal->what, what);
}

void TestScriptSplitter::transactionWordsElsewhereAreNotRefused_data() {
    QTest::addColumn<QByteArray>("input");
    QTest::newRow("savepoint") << QByteArray("SAVEPOINT s; RELEASE SAVEPOINT s; RELEASE s;");
    QTest::newRow("rollback to") << QByteArray("ROLLBACK TO s; ROLLBACK TO SAVEPOINT s;");
    QTest::newRow("rollback work to")
        << QByteArray("ROLLBACK WORK TO s; ROLLBACK TRANSACTION TO s;");
    QTest::newRow("column named begin") << QByteArray("SELECT begin, commit FROM t;");
    QTest::newRow("quoted identifier") << QByteArray("\"commit\";");
    QTest::newRow("string") << QByteArray("SELECT 'BEGIN; COMMIT;';");
    QTest::newRow("function body") << QByteArray(
        "CREATE PROCEDURE p() AS $$ BEGIN COMMIT; ROLLBACK; END $$ LANGUAGE plpgsql;");
    QTest::newRow("CASE ... END") << QByteArray("SELECT CASE WHEN true THEN 1 END;");
    QTest::newRow("longer word") << QByteArray("BEGINNING; COMMITTED; ENDS;");
    QTest::newRow("prepared statement") << QByteArray("PREPARE q AS SELECT 1; EXECUTE q;");
    QTest::newRow("in a comment") << QByteArray("-- COMMIT;\n/* ROLLBACK; */ SELECT 1;");
}

void TestScriptSplitter::transactionWordsElsewhereAreNotRefused() {
    QFETCH(QByteArray, input);
    const Outcome outcome = runEverywhere(input);
    QVERIFY2(!outcome.refusal, outcome.refusal ? outcome.refusal->what.constData() : "");
    QVERIFY(!outcome.texts.isEmpty());
}

void TestScriptSplitter::statementsNeedingTheirOwnTransactionAreRefused_data() {
    QTest::addColumn<QByteArray>("statement");
    QTest::addColumn<QByteArray>("what");

    QTest::newRow("VACUUM") << QByteArray("VACUUM app.item") << QByteArray("VACUUM");
    QTest::newRow("VACUUM with options")
        << QByteArray("vacuum (analyze) t") << QByteArray("VACUUM");
    QTest::newRow("CREATE INDEX CONCURRENTLY") << QByteArray("CREATE INDEX CONCURRENTLY i ON t (x)")
                                               << QByteArray("CREATE INDEX CONCURRENTLY");
    QTest::newRow("CREATE UNIQUE INDEX CONCURRENTLY")
        << QByteArray("create unique index concurrently i on t (x)")
        << QByteArray("CREATE INDEX CONCURRENTLY");
    QTest::newRow("DROP INDEX CONCURRENTLY") << QByteArray("DROP INDEX CONCURRENTLY IF EXISTS i")
                                             << QByteArray("DROP INDEX CONCURRENTLY");
    QTest::newRow("REINDEX CONCURRENTLY")
        << QByteArray("REINDEX TABLE CONCURRENTLY t") << QByteArray("REINDEX CONCURRENTLY");
    QTest::newRow("REINDEX SCHEMA")
        << QByteArray("REINDEX SCHEMA app") << QByteArray("REINDEX SCHEMA");
    QTest::newRow("REINDEX DATABASE")
        << QByteArray("REINDEX DATABASE d") << QByteArray("REINDEX DATABASE");
    QTest::newRow("REINDEX SYSTEM") << QByteArray("REINDEX SYSTEM") << QByteArray("REINDEX SYSTEM");
    QTest::newRow("CREATE DATABASE")
        << QByteArray("CREATE DATABASE d") << QByteArray("CREATE DATABASE");
    QTest::newRow("DROP DATABASE") << QByteArray("DROP DATABASE d") << QByteArray("DROP DATABASE");
    QTest::newRow("CREATE TABLESPACE")
        << QByteArray("CREATE TABLESPACE s LOCATION '/x'") << QByteArray("CREATE TABLESPACE");
    QTest::newRow("DROP TABLESPACE")
        << QByteArray("DROP TABLESPACE s") << QByteArray("DROP TABLESPACE");
    QTest::newRow("ALTER SYSTEM") << QByteArray("ALTER SYSTEM SET work_mem = '64MB'")
                                  << QByteArray("ALTER SYSTEM");
    QTest::newRow("DISCARD ALL") << QByteArray("DISCARD ALL") << QByteArray("DISCARD ALL");
}

void TestScriptSplitter::statementsNeedingTheirOwnTransactionAreRefused() {
    QFETCH(QByteArray, statement);
    QFETCH(QByteArray, what);
    // Three statements and a comment first, so the line is not trivially 1.
    const QByteArray input = "SELECT 1;\nSELECT 2;\n-- now\n" + statement + ";\nSELECT 3;";
    const std::optional<ScriptRefusal> refusal = refusalOf(input);
    QVERIFY(refusal.has_value());
    QCOMPARE(refusal->reason, Reason::NeedsOwnTransaction);
    QCOMPARE(refusal->line, 4);
    QCOMPARE(refusal->what, what);
}

void TestScriptSplitter::transactionSafeLookAlikesAreNotRefused_data() {
    QTest::addColumn<QByteArray>("input");
    QTest::newRow("plain index") << QByteArray(
        "CREATE INDEX i ON t (x); CREATE UNIQUE INDEX u ON t (y);");
    QTest::newRow("index named concurrently_idx")
        << QByteArray("CREATE INDEX concurrently_idx ON t (x);");
    QTest::newRow("plain drop index") << QByteArray("DROP INDEX i;");
    QTest::newRow("plain reindex") << QByteArray("REINDEX TABLE t; REINDEX INDEX i;");
    QTest::newRow("analyze") << QByteArray("ANALYZE t;");
    QTest::newRow("column named vacuum") << QByteArray("SELECT vacuum FROM t;");
    QTest::newRow("discard temp") << QByteArray("DISCARD TEMP;");
    QTest::newRow("alter table") << QByteArray("ALTER TABLE t ADD COLUMN system int;");
    QTest::newRow("create schema") << QByteArray("CREATE SCHEMA database;");
    QTest::newRow("in a function body")
        << QByteArray("CREATE FUNCTION f() RETURNS void AS $$ VACUUM $$ LANGUAGE sql;");
}

void TestScriptSplitter::transactionSafeLookAlikesAreNotRefused() {
    QFETCH(QByteArray, input);
    const Outcome outcome = runEverywhere(input);
    QVERIFY2(!outcome.refusal, outcome.refusal ? outcome.refusal->what.constData() : "");
    QVERIFY(!outcome.texts.isEmpty());
}

void TestScriptSplitter::aNulByteInAStatementIsRefusedWithItsLine_data() {
    QTest::addColumn<QByteArray>("input");
    QTest::addColumn<qint64>("line");
    const QByteArray nul(1, '\0');
    QTest::newRow("before WHERE") << QByteArray("SELECT 1;\nDELETE FROM t" + nul + " WHERE id = 5;")
                                  << qint64{2};
    QTest::newRow("on a later line of the statement")
        << QByteArray("UPDATE t\nSET x = 1\n" + nul + "WHERE id = 5;") << qint64{3};
    QTest::newRow("inside a quote") << QByteArray("SELECT 'a" + nul + "b';") << qint64{1};
    QTest::newRow("in the last statement, unterminated")
        << QByteArray("SELECT 1;\n\nSELECT 2" + nul) << qint64{3};
}

void TestScriptSplitter::aNulByteInAStatementIsRefusedWithItsLine() {
    QFETCH(QByteArray, input);
    QFETCH(qint64, line);
    // Every chunking, because the statement is assembled from spans of
    // several chunks and the byte must be found whichever span holds it.
    for (qsizetype cut = 1; cut <= input.size(); ++cut) {
        ScriptSplitter splitter;
        for (qsizetype at = 0; at < input.size(); at += cut) {
            splitter.feed(QByteArrayView(input.constData() + at, std::min(cut, input.size() - at)));
        }
        splitter.finish();
        while (splitter.next()) {
        }
        QVERIFY2(splitter.refusal().has_value(), QByteArray::number(cut).constData());
        QCOMPARE(splitter.refusal()->reason, Reason::NulByte);
        QCOMPARE(splitter.refusal()->line, line);
    }
}

void TestScriptSplitter::metaCommandsAreRefusedWithTheirLine_data() {
    QTest::addColumn<QByteArray>("input");
    QTest::addColumn<qint64>("line");
    QTest::addColumn<QByteArray>("what");

    const QByteArray before = "SELECT 1;\nSELECT 2;\n\n-- load\n\n\n";
    QTest::newRow("\\copy") << before + "\\copy t FROM 'x.csv' CSV" << qint64{7}
                            << QByteArray("\\copy");
    QTest::newRow("\\set") << before + "\\set ON_ERROR_STOP on" << qint64{7} << QByteArray("\\set");
    QTest::newRow("\\echo at the end") << before + "\\echo" << qint64{7} << QByteArray("\\echo");
    QTest::newRow("\\gset after a query")
        << QByteArray("SELECT 1 AS x \\gset\n") << qint64{1} << QByteArray("\\gset");
    QTest::newRow("\\!") << QByteArray("\n\\! rm -rf /") << qint64{2} << QByteArray("\\!");
    QTest::newRow("bare backslash") << QByteArray("SELECT 1 \\ ;") << qint64{1} << QByteArray("\\");
}

void TestScriptSplitter::metaCommandsAreRefusedWithTheirLine() {
    QFETCH(QByteArray, input);
    QFETCH(qint64, line);
    QFETCH(QByteArray, what);
    const std::optional<ScriptRefusal> refusal = refusalOf(input);
    QVERIFY(refusal.has_value());
    QCOMPARE(refusal->reason, Reason::MetaCommand);
    QCOMPARE(refusal->line, line);
    QCOMPARE(refusal->what, what);
}

void TestScriptSplitter::backslashesInsideQuotesAndCommentsAreNotRefused() {
    const QByteArray input = "SELECT E'\\n\\t\\'', 'C:\\dir\\', \"a\\b\";\n"
                             "-- \\copy in a comment\n"
                             "/* \\set */ SELECT $$ \\echo $$;";
    const Outcome outcome = runEverywhere(input);
    QVERIFY(!outcome.refusal);
    QCOMPARE(outcome.texts.size(), 2);
}

void TestScriptSplitter::aRefusalLateInTheFileWithholdsEverything() {
    // Statements before the refusal must not trickle out: a caller that sent
    // them and only then looked at refusal() would already be inside the run.
    QByteArray input;
    for (int i = 0; i < 100; ++i) {
        input += "INSERT INTO t VALUES (" + QByteArray::number(i) + ");\n";
    }
    input += "COMMIT;\n";

    ScriptSplitter splitter;
    splitter.feed(input.first(input.size() - 2));
    // Everything up to the COMMIT has been split and can be taken...
    QVERIFY(splitter.next().has_value());
    splitter.feed(input.last(2));
    splitter.finish();
    // ...until the refusal, after which nothing more comes out.
    QVERIFY(!splitter.next().has_value());
    QCOMPARE(splitter.refusal()->line, 101);

    // Feeding more after a refusal changes nothing.
    splitter.feed("SELECT 1;");
    QVERIFY(!splitter.next().has_value());
    QCOMPARE(splitter.refusal()->line, 101);
}

void TestScriptSplitter::unterminatedInputIsRefusedWithTheOpeningLine_data() {
    QTest::addColumn<QByteArray>("input");
    QTest::addColumn<qint64>("line");
    QTest::addColumn<QByteArray>("what");

    QTest::newRow("quote") << QByteArray("SELECT 1;\nSELECT 'oops;\nSELECT 3;") << qint64{2}
                           << QByteArray("'");
    QTest::newRow("identifier") << QByteArray("SELECT \"oops") << qint64{1} << QByteArray("\"");
    QTest::newRow("E-string backslash")
        << QByteArray("\n\nSELECT E'oops\\'") << qint64{3} << QByteArray("'");
    QTest::newRow("dollar body") << QByteArray("SELECT 1;\n\nDO $body$ BEGIN\nEND $$;") << qint64{3}
                                 << QByteArray("$body$");
    QTest::newRow("comment, nothing open")
        << QByteArray("SELECT 1;\n/* a /* b */\nSELECT 2;") << qint64{2} << QByteArray("/*");
}

void TestScriptSplitter::unterminatedInputIsRefusedWithTheOpeningLine() {
    QFETCH(QByteArray, input);
    QFETCH(qint64, line);
    QFETCH(QByteArray, what);
    const std::optional<ScriptRefusal> refusal = refusalOf(input);
    QVERIFY(refusal.has_value());
    QCOMPARE(refusal->reason, Reason::Unterminated);
    QCOMPARE(refusal->line, line);
    QCOMPARE(refusal->what, what);
}

void TestScriptSplitter::anOversizedStatementIsRefused() {
    // A stray quote on line 3 turns the rest of the file into one string.
    // Without a limit that is one statement the size of the file in memory.
    QByteArray input = "SELECT 1;\n\nSELECT 'oops;\n";
    for (int i = 0; i < 200; ++i) {
        input += "INSERT INTO t VALUES (1);\n";
    }
    ScriptSplitter splitter(ScriptSplitter::Limits{.maxStatementBytes = 1024});
    for (qsizetype at = 0; at < input.size(); at += 100) {
        splitter.feed(input.mid(at, 100));
        QVERIFY(splitter.bufferedBytes() <= 1024);
    }
    splitter.finish();
    QVERIFY(splitter.refusal().has_value());
    QCOMPARE(splitter.refusal()->reason, Reason::StatementTooLarge);
    QCOMPARE(splitter.refusal()->line, 3);
    QVERIFY(!splitter.next().has_value());
}

void TestScriptSplitter::anOversizedStatementOutsideAQuoteIsRefused() {
    // The same limit when nothing is open: a generated expression with no
    // semicolon. Kept separate from the quoted case because the two reach
    // the limit through different paths in the splitter.
    QByteArray input = "SELECT 1;\nSELECT 0";
    for (int i = 0; i < 2000; ++i) {
        input += "-1";
    }
    ScriptSplitter splitter(ScriptSplitter::Limits{.maxStatementBytes = 1024});
    for (qsizetype at = 0; at < input.size(); at += 100) {
        splitter.feed(input.mid(at, 100));
        QVERIFY(splitter.bufferedBytes() <= 1024);
    }
    splitter.finish();
    QVERIFY(splitter.refusal().has_value());
    QCOMPARE(splitter.refusal()->reason, Reason::StatementTooLarge);
    QCOMPARE(splitter.refusal()->line, 2);
}

void TestScriptSplitter::aStatementJustUnderTheLimitIsAccepted() {
    const QByteArray statement = "SELECT '" + QByteArray(1024 - 9, 'x') + "'";
    QCOMPARE(statement.size(), 1024);
    ScriptSplitter splitter(ScriptSplitter::Limits{.maxStatementBytes = 1024});
    splitter.feed(statement + ";\n");
    splitter.finish();
    QVERIFY(!splitter.refusal().has_value());
    QCOMPARE(splitter.next()->text, statement);
}

void TestScriptSplitter::errorPositionsNameTheFileLine_data() {
    QTest::addColumn<QByteArray>("text");
    QTest::addColumn<int>("position");
    QTest::addColumn<qint64>("line");

    // The statement starts on line 10 of the file.
    const QByteArray three = "INSERT INTO t\nVALUES (1),\n       (oops)";
    QTest::newRow("no position") << three << 0 << qint64{10};
    QTest::newRow("first line") << three << 8 << qint64{10};
    QTest::newRow("second line") << three << 15 << qint64{11};
    QTest::newRow("third line") << three << 35 << qint64{12};
    QTest::newRow("past the end") << three << 999 << qint64{12};

    // "ä€😀" is 9 bytes but 3 characters. The `x` is character 16; byte 16
    // is inside the emoji, so counting bytes would put it on the first line.
    const QByteArray wide = "SELECT 'ä€😀'\n, x";
    QTest::newRow("after multibyte characters") << wide << 16 << qint64{11};
    QTest::newRow("on the multibyte line") << wide << 10 << qint64{10};
}

void TestScriptSplitter::errorPositionsNameTheFileLine() {
    QFETCH(QByteArray, text);
    QFETCH(int, position);
    QFETCH(qint64, line);
    const ScriptStatement statement{.text = text, .firstLine = 10, .byteOffset = 0, .ordinal = 1};
    QCOMPARE(lineOfPosition(statement, position), line);
}

void TestScriptSplitter::memoryStaysBoundedByOneStatement() {
    qsizetype expectedStatements = 0;
    qint64 lastLine = 0;
    const QByteArray script =
        generatedScript(qsizetype{24} * 1024 * 1024, expectedStatements, lastLine);

    constexpr qsizetype kChunk = qsizetype{1024} * 1024;
    ScriptSplitter splitter;
    qsizetype statements = 0;
    qsizetype longest = 0;
    qsizetype mostBuffered = 0;
    qint64 finalLine = 0;
    QElapsedTimer timer;
    timer.start();
    for (qsizetype at = 0; at < script.size(); at += kChunk) {
        splitter.feed(
            QByteArrayView(script.constData() + at, std::min(kChunk, script.size() - at)));
        mostBuffered = std::max(mostBuffered, splitter.bufferedBytes());
        while (std::optional<ScriptStatement> statement = splitter.next()) {
            ++statements;
            longest = std::max(longest, statement->text.size());
            finalLine = statement->firstLine;
        }
    }
    splitter.finish();
    while (std::optional<ScriptStatement> statement = splitter.next()) {
        ++statements;
        finalLine = statement->firstLine;
    }
    const qint64 elapsedMs = std::max<qint64>(1, timer.elapsed());

    QVERIFY(!splitter.refusal().has_value());
    QCOMPARE(statements, expectedStatements);
    QCOMPARE(finalLine, lastLine);
    // What is held between chunks is the one statement cut by the border, not
    // the chunk and not the file.
    QVERIFY2(mostBuffered <= longest, QByteArray::number(mostBuffered).constData());
    QVERIFY(longest < 1024);

    // Recorded, not asserted here: the budget belongs to the runner (step 2).
    qInfo("split %.1f MB, %lld statements, in %lld ms: %.0f MB/s",
          script.size() / 1e6,
          static_cast<long long>(statements),
          static_cast<long long>(elapsedMs),
          (script.size() / 1e6) / (static_cast<double>(elapsedMs) / 1000.0));
}

QTEST_GUILESS_MAIN(TestScriptSplitter)
#include "tst_scriptsplitter.moc"
