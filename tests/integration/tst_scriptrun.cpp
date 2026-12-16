// SPDX-License-Identifier: GPL-3.0-or-later
//
// ScriptRun end to end: a file on disk, the check, the reader thread and a
// session of its own, against a real server.

#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <functional>
#include <memory>

#include "PgSessionHarness.h"
#include "PgTestFixture.h"
#include "app/ScriptRun.h"
#include "support/TestSupport.h"

using namespace bazashi;
using app::ScriptRun;
using db::ScriptOutcome;

namespace {

constexpr auto kTable = "app.script_run_test";

QString writeFile(const QTemporaryDir& directory, const QByteArray& bytes) {
    const QString path = directory.filePath(QStringLiteral("script.sql"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return {};
    }
    file.write(bytes);
    return path;
}

QByteArray inserts(int count, int padding = 0) {
    QByteArray sql;
    const QByteArray pad(padding, 'x');
    for (int i = 1; i <= count; ++i) {
        sql += "INSERT INTO " + QByteArray(kTable) + " VALUES (" + QByteArray::number(i) + ");";
        if (padding > 0) {
            sql += " -- " + pad;
        }
        sql += '\n';
    }
    return sql;
}

struct Finished {
    bool ok = false;
    db::ScriptSummary summary;
};

Finished runToEnd(ScriptRun& run,
                  db::ScriptMode mode,
                  const std::function<void()>& onStarted = {},
                  int timeoutMs = 120000) {
    QSignalSpy checked(&run, &ScriptRun::checked);
    run.check(false);
    if (!test::waitForCount(checked, 1, 30000) || run.stage() != ScriptRun::Stage::Checked) {
        return {};
    }
    QSignalSpy finished(&run, &ScriptRun::finished);
    QMetaObject::Connection connection;
    if (onStarted) {
        connection = QObject::connect(&run, &ScriptRun::started, &run, onStarted);
    }
    run.start(mode, test::passwordFromDsn());
    const bool done = test::waitForCount(finished, 1, timeoutMs);
    QObject::disconnect(connection);
    if (!done) {
        return {};
    }
    return {.ok = true, .summary = qvariant_cast<db::ScriptSummary>(finished.at(0).at(0))};
}

} // namespace

class TestScriptRun : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void aDryRunFromAFileSavesNothing();
    void commitFromAFileSavesEverything();
    void aFileThatGrowsDuringTheRunRollsBack();

private:
    qint64 rowCount();
    QTemporaryDir m_directory;
    std::unique_ptr<test::SessionHarness> m_setup;
};

void TestScriptRun::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    QVERIFY(m_directory.isValid());
    m_setup = std::make_unique<test::SessionHarness>();
    QVERIFY(m_setup->open());
    m_setup->run(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QLatin1String(kTable)));
    const auto created = m_setup->run(
        QStringLiteral("CREATE TABLE %1 (id int PRIMARY KEY)").arg(QLatin1String(kTable)));
    QVERIFY(!created.summary.error.isError());
}

void TestScriptRun::cleanup() {
    if (m_setup) {
        m_setup->run(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QLatin1String(kTable)));
        m_setup.reset();
    }
}

qint64 TestScriptRun::rowCount() {
    return m_setup->run(QStringLiteral("SELECT count(*) FROM %1").arg(QLatin1String(kTable)))
        .cell(0, 0)
        .toLongLong();
}

void TestScriptRun::aDryRunFromAFileSavesNothing() {
    ScriptRun run(writeFile(m_directory, inserts(500)), test::configFromDsn());
    const Finished result = runToEnd(run, db::ScriptMode::DryRun);
    QVERIFY(result.ok);
    QCOMPARE(result.summary.outcome, ScriptOutcome::Checked);
    QCOMPARE(result.summary.done, 500);
    QCOMPARE(rowCount(), 0);
}

void TestScriptRun::commitFromAFileSavesEverything() {
    ScriptRun run(writeFile(m_directory, inserts(500)), test::configFromDsn());
    const Finished result = runToEnd(run, db::ScriptMode::Commit);
    QVERIFY(result.ok);
    QCOMPARE(result.summary.outcome, ScriptOutcome::Committed);
    QCOMPARE(rowCount(), 500);
}

void TestScriptRun::aFileThatGrowsDuringTheRunRollsBack() {
    // About 12 MB: far more than the reader reads ahead, so the end of the
    // file is still unread when it grows.
    const QString path = writeFile(m_directory, inserts(50000, 200));
    ScriptRun run(path, test::configFromDsn());
    const Finished result = runToEnd(run, db::ScriptMode::Commit, [&path] {
        QFile file(path);
        if (file.open(QIODevice::Append)) {
            file.write("DELETE FROM app.script_run_test;\n");
        }
    });
    QVERIFY(result.ok);
    QCOMPARE(result.summary.outcome, ScriptOutcome::Failed);
    QCOMPARE(result.summary.error.kind(), core::ErrorKind::Input);
    QCOMPARE(rowCount(), 0);
}

BAZASHI_INTEGRATION_MAIN(TestScriptRun)
#include "tst_scriptrun.moc"
