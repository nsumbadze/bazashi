// SPDX-License-Identifier: GPL-3.0-or-later
//
// ScriptRun up to the point where it would connect. Everything here is
// decided before a session exists, so none of it needs a database.

#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "app/ScriptRun.h"
#include "db/api/ScriptRun.h"
#include "support/TestSupport.h"

using namespace bazashi;
using app::ScriptRun;

namespace {

QString writeFile(const QTemporaryDir& directory, const QString& name, const QByteArray& bytes) {
    const QString path = directory.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return {};
    }
    file.write(bytes);
    return path;
}

db::ConnectionConfig someTarget(bool readOnly = false) {
    db::ConnectionConfig config;
    config.host = QStringLiteral("127.0.0.1");
    config.port = 1; // never connected to
    config.database = QStringLiteral("none");
    config.user = QStringLiteral("none");
    config.readOnly = readOnly;
    return config;
}

core::sql::ScriptCheck checkAndWait(ScriptRun& run, bool countKinds = false) {
    QSignalSpy checked(&run, &ScriptRun::checked);
    run.check(countKinds);
    if (!test::waitForCount(checked, 1, 10000)) {
        return {};
    }
    return qvariant_cast<core::sql::ScriptCheck>(checked.at(0).at(0));
}

db::ScriptSummary startAndWait(ScriptRun& run, db::ScriptMode mode) {
    QSignalSpy finished(&run, &ScriptRun::finished);
    run.start(mode, QString());
    if (!test::waitForCount(finished, 1, 5000)) {
        return {};
    }
    return qvariant_cast<db::ScriptSummary>(finished.at(0).at(0));
}

} // namespace

class TestScriptRun : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aCleanFilePassesTheCheck();
    void aRefusedFileStopsAtTheCheck();
    void productionGetsAKindSummary();
    void aMissingFileIsAReadError();
    void startingWithoutACheckIsRefused();
    void startingARefusedFileIsRefused();
    void commitOnAReadOnlyConnectionIsRefusedBeforeConnecting();
    void aFileChangedAfterTheCheckIsRefusedBeforeConnecting();
    void aRefusedStartDoesNotCountAsACheck();
    void aResultKeepsOnlyTheStartOfItsStatement();

private:
    QTemporaryDir m_directory;
};

void TestScriptRun::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|QThread")));
    QVERIFY(m_directory.isValid());
}

void TestScriptRun::aCleanFilePassesTheCheck() {
    const QString path = writeFile(m_directory,
                                   QStringLiteral("clean.sql"),
                                   "CREATE TABLE t (x int);\nINSERT INTO t VALUES (1);\n");
    ScriptRun run(path, someTarget());
    const core::sql::ScriptCheck check = checkAndWait(run);
    QVERIFY(check.ok());
    QCOMPARE(check.statements, 2);
    QCOMPARE(run.stage(), ScriptRun::Stage::Checked);
}

void TestScriptRun::aRefusedFileStopsAtTheCheck() {
    const QString path = writeFile(m_directory,
                                   QStringLiteral("refused.sql"),
                                   "INSERT INTO t VALUES (1);\n\\copy t FROM 'x.csv'\n");
    ScriptRun run(path, someTarget());
    const core::sql::ScriptCheck check = checkAndWait(run);
    QVERIFY(!check.ok());
    QVERIFY(check.refusal.has_value());
    QCOMPARE(check.refusal->line, 2);
    QCOMPARE(run.stage(), ScriptRun::Stage::Refused);
}

void TestScriptRun::productionGetsAKindSummary() {
    const QString path = writeFile(m_directory,
                                   QStringLiteral("kinds.sql"),
                                   "DELETE FROM t;\nINSERT INTO t VALUES (1);\nDROP TABLE u;\n");
    ScriptRun run(path, someTarget());
    const core::sql::ScriptCheck check = checkAndWait(run, /*countKinds=*/true);
    QVERIFY(check.ok());
    QCOMPARE(check.count(core::sql::StatementKind::Write), 2);
    QCOMPARE(check.count(core::sql::StatementKind::Destructive), 1);
    QCOMPARE(check.unqualifiedWrites, 1);
}

void TestScriptRun::aMissingFileIsAReadError() {
    ScriptRun run(m_directory.filePath(QStringLiteral("absent.sql")), someTarget());
    const core::sql::ScriptCheck check = checkAndWait(run);
    QVERIFY(!check.ok());
    QVERIFY(!check.readError.isEmpty());
}

void TestScriptRun::startingWithoutACheckIsRefused() {
    const QString path = writeFile(m_directory, QStringLiteral("unchecked.sql"), "SELECT 1;\n");
    ScriptRun run(path, someTarget());
    const db::ScriptSummary summary = startAndWait(run, db::ScriptMode::DryRun);
    QCOMPARE(summary.outcome, db::ScriptOutcome::NotRun);
    QVERIFY(summary.error.isError());
}

void TestScriptRun::startingARefusedFileIsRefused() {
    const QString path =
        writeFile(m_directory, QStringLiteral("commit.sql"), "SELECT 1;\nCOMMIT;\n");
    ScriptRun run(path, someTarget());
    QVERIFY(!checkAndWait(run).ok());
    const db::ScriptSummary summary = startAndWait(run, db::ScriptMode::DryRun);
    QCOMPARE(summary.outcome, db::ScriptOutcome::NotRun);
}

void TestScriptRun::commitOnAReadOnlyConnectionIsRefusedBeforeConnecting() {
    const QString path = writeFile(m_directory, QStringLiteral("ro.sql"), "SELECT 1;\n");
    ScriptRun run(path, someTarget(/*readOnly=*/true));
    QVERIFY(checkAndWait(run).ok());
    const db::ScriptSummary summary = startAndWait(run, db::ScriptMode::Commit);
    QCOMPARE(summary.outcome, db::ScriptOutcome::NotRun);
    QVERIFY(summary.error.message().contains(QStringLiteral("25006")));
}

void TestScriptRun::aFileChangedAfterTheCheckIsRefusedBeforeConnecting() {
    const QString path = writeFile(m_directory, QStringLiteral("changed.sql"), "SELECT 1;\n");
    ScriptRun run(path, someTarget());
    QVERIFY(checkAndWait(run).ok());

    // A different size is enough; the timestamp may not move within the
    // filesystem's resolution.
    QFile file(path);
    QVERIFY(file.open(QIODevice::Append));
    file.write("DELETE FROM t;\n");
    file.close();

    const db::ScriptSummary summary = startAndWait(run, db::ScriptMode::DryRun);
    QCOMPARE(summary.outcome, db::ScriptOutcome::NotRun);
    QCOMPARE(summary.error.kind(), core::ErrorKind::Input);
}

void TestScriptRun::aRefusedStartDoesNotCountAsACheck() {
    // The first start is refused for want of a check and leaves the run
    // Finished; the second must be refused for the same reason, not let
    // through because a finished run may start again.
    const QString path = writeFile(m_directory, QStringLiteral("twice.sql"), "SELECT 1;\n");
    ScriptRun run(path, someTarget());
    QCOMPARE(startAndWait(run, db::ScriptMode::DryRun).outcome, db::ScriptOutcome::NotRun);
    const db::ScriptSummary second = startAndWait(run, db::ScriptMode::DryRun);
    QCOMPARE(second.outcome, db::ScriptOutcome::NotRun);
    // Not the file-changed refusal (kind Input) a regression would produce.
    QCOMPARE(second.error.kind(), core::ErrorKind::Internal);
}

void TestScriptRun::aResultKeepsOnlyTheStartOfItsStatement() {
    // A short statement is kept whole.
    QCOMPARE(db::statementHead("SELECT * FROM t"), QByteArray("SELECT * FROM t"));
    QCOMPARE(db::statementHead(QByteArray(db::kStatementHeadBytes, 'x')).size(),
             db::kStatementHeadBytes);

    // A long one is cut at the limit.
    const QByteArray longOne = "SELECT * FROM t WHERE x IN (" + QByteArray(10000, '1') + ")";
    QCOMPARE(db::statementHead(longOne).size(), db::kStatementHeadBytes);
    QVERIFY(longOne.startsWith(db::statementHead(longOne)));

    // Never inside a character: "ა" is three bytes, so a limit that falls on
    // its second or third byte keeps none of it.
    const QByteArray georgian = QStringLiteral("abაcd").toUtf8();
    QCOMPARE(georgian.size(), 7);
    QCOMPARE(db::statementHead(georgian, 2), QByteArray("ab"));
    QCOMPARE(db::statementHead(georgian, 3), QByteArray("ab"));
    QCOMPARE(db::statementHead(georgian, 4), QByteArray("ab"));
    QCOMPARE(db::statementHead(georgian, 5), georgian.first(5));
    QCOMPARE(QString::fromUtf8(db::statementHead(georgian, 5)), QStringLiteral("abა"));
    QCOMPARE(db::statementHead(georgian, 0), QByteArray());
}

QTEST_GUILESS_MAIN(TestScriptRun)
#include "tst_scriptrun.moc"
