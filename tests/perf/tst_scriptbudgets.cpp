// SPDX-License-Identifier: GPL-3.0-or-later
//
// Run SQL file budgets: a 50 MB, 200,000-statement script, generated here at
// run time, against `psql -1 -f` as the reference. Every number is recorded;
// only egregious breaches fail (docs/07-performance-budgets.md).

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <deque>
#include <functional>
#include <memory>

#include "PgSessionHarness.h"
#include "PgTestFixture.h"
#include "app/ScriptRun.h"
#include "support/TestSupport.h"

using namespace bazashi;
using app::ScriptRun;

namespace {

constexpr auto kTable = "app.script_perf";
constexpr int kStatements = 200000;
constexpr int kLatencyStatements = 3000;

qint64 currentRssKb() {
    QFile status(QStringLiteral("/proc/self/status"));
    if (!status.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return -1;
    }
    // readLine until empty, never atEnd(): procfs reports a size of zero.
    while (true) {
        const QByteArray line = status.readLine();
        if (line.isEmpty()) {
            return -1;
        }
        if (line.startsWith("VmRSS:")) {
            return line.mid(6).replace("kB", "").trimmed().toLongLong();
        }
    }
}

/// About 256 bytes per statement: 200,000 of them make the 50 MB fixture.
QByteArray fixture(int statements) {
    QByteArray sql;
    sql.reserve(qsizetype{statements} * 260);
    const QByteArray pad(200, 'x');
    for (int i = 1; i <= statements; ++i) {
        sql += "INSERT INTO " + QByteArray(kTable) + " VALUES (" + QByteArray::number(i) + ", '" +
               pad + "');\n";
    }
    return sql;
}

QString writeFile(const QTemporaryDir& directory, const QString& name, const QByteArray& bytes) {
    const QString path = directory.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return {};
    }
    file.write(bytes);
    return path;
}

/// Forwards TCP both ways, holding every read for `delayMs` first. Two
/// directions make the round trip `2 * delayMs` longer. Runs on a thread of
/// its own so the GUI-thread heartbeat measures bazashi, not the proxy.
class LatencyProxy : public QObject {
public:
    LatencyProxy(QString upstreamHost, quint16 upstreamPort, int delayMs)
        : m_host(std::move(upstreamHost)),
          m_port(upstreamPort),
          m_delayMs(delayMs) {}

    quint16 listen() {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* client = m_server.nextPendingConnection()) {
                auto* upstream = new QTcpSocket(client);
                upstream->connectToHost(m_host, m_port);
                pipe(client, upstream);
                pipe(upstream, client);
                connect(
                    client, &QTcpSocket::disconnected, upstream, &QTcpSocket::disconnectFromHost);
                connect(
                    upstream, &QTcpSocket::disconnected, client, &QTcpSocket::disconnectFromHost);
                connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
            }
        });
        m_server.listen(QHostAddress::LocalHost, 0);
        return m_server.serverPort();
    }

private:
    struct Pending {
        qint64 due = 0;
        QByteArray bytes;
    };

    void pipe(QTcpSocket* from, QTcpSocket* to) {
        auto queue = std::make_shared<std::deque<Pending>>();
        auto* timer = new QTimer(from);
        timer->setTimerType(Qt::PreciseTimer);
        timer->setSingleShot(true);
        const auto flush = [this, queue, timer, to] {
            const qint64 now = m_clock.elapsed();
            while (!queue->empty() && queue->front().due <= now) {
                to->write(queue->front().bytes);
                queue->pop_front();
            }
            if (!queue->empty()) {
                timer->start(static_cast<int>(queue->front().due - now));
            }
        };
        connect(timer, &QTimer::timeout, from, flush);
        connect(from, &QTcpSocket::readyRead, from, [this, from, queue, timer] {
            queue->push_back({.due = m_clock.elapsed() + m_delayMs, .bytes = from->readAll()});
            if (!timer->isActive()) {
                timer->start(m_delayMs);
            }
        });
    }

    QTcpServer m_server{this};
    QElapsedTimer m_clock = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    QString m_host;
    quint16 m_port;
    int m_delayMs;
};

struct Measured {
    bool finished = false;
    db::ScriptSummary summary;
    qint64 checkMs = -1;
    qint64 firstStatementMs = -1;
    qint64 runMs = -1;
    qint64 worstGapMs = 0;
    qint64 peakRssDeltaKb = 0;
};

Measured runAndMeasure(const QString& path,
                       const db::ConnectionConfig& target,
                       db::ScriptMode mode,
                       const std::function<void(ScriptRun&)>& onFirstStatement = {}) {
    Measured measured;
    const qint64 rssBefore = currentRssKb();
    QElapsedTimer beat;
    beat.start();
    QTimer heartbeat;
    heartbeat.setInterval(5);
    QObject::connect(&heartbeat, &QTimer::timeout, [&] {
        measured.worstGapMs = std::max(measured.worstGapMs, beat.restart());
        measured.peakRssDeltaKb = std::max(measured.peakRssDeltaKb, currentRssKb() - rssBefore);
    });
    heartbeat.start();

    ScriptRun run(path, target);
    QElapsedTimer clock;
    clock.start();
    QSignalSpy checked(&run, &ScriptRun::checked);
    run.check(false);
    if (!test::waitForCount(checked, 1, 60000) || run.stage() != ScriptRun::Stage::Checked) {
        return measured;
    }
    measured.checkMs = clock.elapsed();

    QSignalSpy finished(&run, &ScriptRun::finished);
    QObject::connect(&run, &ScriptRun::progress, &run, [&](const db::ScriptProgress& progress) {
        if (measured.firstStatementMs < 0 && progress.sent > 0) {
            measured.firstStatementMs = clock.elapsed();
            if (onFirstStatement) {
                onFirstStatement(run);
            }
        }
    });
    clock.restart();
    // The heartbeat restarts here: the check's own gaps are not the run's.
    beat.restart();
    measured.worstGapMs = 0;
    run.start(mode, test::passwordFromDsn());
    if (!test::waitForCount(finished, 1, 900000)) {
        return measured;
    }
    measured.runMs = clock.elapsed();
    measured.finished = true;
    measured.summary = qvariant_cast<db::ScriptSummary>(finished.at(0).at(0));
    return measured;
}

/// `psql -1 -f`, the reference. The password goes in a 0600 PGPASSFILE, never
/// in argv or the environment (AGENTS.md). -1 when psql is not installed.
qint64
psqlMs(const QTemporaryDir& directory, const QString& path, const QString& host, quint16 port) {
    const QString psql = QStandardPaths::findExecutable(QStringLiteral("psql"));
    if (psql.isEmpty()) {
        return -1;
    }
    const db::ConnectionConfig config = test::configFromDsn();
    const QString passfile = directory.filePath(QStringLiteral("pgpass"));
    {
        QFile file(passfile);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return -1;
        }
        file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        file.write(
            QStringLiteral("*:*:*:%1:%2\n").arg(config.user, test::passwordFromDsn()).toUtf8());
    }
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.remove(QStringLiteral("PGPASSWORD"));
    environment.insert(QStringLiteral("PGPASSFILE"), passfile);
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::MergedChannels);
    QElapsedTimer clock;
    clock.start();
    process.start(psql,
                  {QStringLiteral("-X"),
                   QStringLiteral("-q"),
                   QStringLiteral("-1"),
                   QStringLiteral("-v"),
                   QStringLiteral("ON_ERROR_STOP=1"),
                   QStringLiteral("-h"),
                   host,
                   QStringLiteral("-p"),
                   QString::number(port),
                   QStringLiteral("-U"),
                   config.user,
                   QStringLiteral("-d"),
                   config.database,
                   QStringLiteral("-f"),
                   path});
    if (!process.waitForFinished(900000) || process.exitCode() != 0) {
        qWarning("psql failed: %s", process.readAll().constData());
        return -1;
    }
    return clock.elapsed();
}

} // namespace

class TestScriptBudgets : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void fiftyMegabytesOnLocalhost();
    void twoMillisecondsOfLatency();
    void cancelRollsBackPromptly();

private:
    qint64 rowCount();
    void truncate();
    QTemporaryDir m_directory;
    std::unique_ptr<test::SessionHarness> m_setup;
};

void TestScriptBudgets::init() {
    QVERIFY(m_directory.isValid());
    m_setup = std::make_unique<test::SessionHarness>();
    QVERIFY(m_setup->open());
    m_setup->run(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QLatin1String(kTable)));
    QVERIFY(
        !m_setup
             ->run(QStringLiteral("CREATE TABLE %1 (id int, pad text)").arg(QLatin1String(kTable)))
             .summary.error.isError());
}

void TestScriptBudgets::cleanup() {
    if (m_setup) {
        m_setup->run(QStringLiteral("DROP TABLE IF EXISTS %1").arg(QLatin1String(kTable)));
        m_setup.reset();
    }
}

qint64 TestScriptBudgets::rowCount() {
    return m_setup->run(QStringLiteral("SELECT count(*) FROM %1").arg(QLatin1String(kTable)))
        .cell(0, 0)
        .toLongLong();
}

void TestScriptBudgets::truncate() {
    m_setup->run(QStringLiteral("TRUNCATE %1").arg(QLatin1String(kTable)));
}

void TestScriptBudgets::fiftyMegabytesOnLocalhost() {
    const QByteArray sql = fixture(kStatements);
    const QString path = writeFile(m_directory, QStringLiteral("fifty.sql"), sql);
    const db::ConnectionConfig target = test::configFromDsn();

    const Measured ours = runAndMeasure(path, target, db::ScriptMode::Commit);
    QVERIFY2(ours.finished, "the run did not finish");
    QCOMPARE(ours.summary.outcome, db::ScriptOutcome::Committed);
    QCOMPARE(rowCount(), kStatements);
    truncate();

    const qint64 reference = psqlMs(m_directory, path, target.host, target.port);
    if (reference >= 0) {
        QCOMPARE(rowCount(), kStatements);
        truncate();
    }

    qInfo("fixture: %lld MB, %d statements", static_cast<long long>(sql.size() >> 20), kStatements);
    qInfo("check pass: %lld ms", static_cast<long long>(ours.checkMs));
    qInfo("first statement sent: %lld ms after start",
          static_cast<long long>(ours.firstStatementMs));
    qInfo("run: %lld ms", static_cast<long long>(ours.runMs));
    qInfo("psql -1 -f: %lld ms%s",
          static_cast<long long>(reference),
          reference < 0 ? " (psql not available)" : "");
    if (reference > 0) {
        qInfo("bazashi / psql: %.2f",
              static_cast<double>(ours.runMs) / static_cast<double>(reference));
    }
    qInfo("worst event-loop gap: %lld ms", static_cast<long long>(ours.worstGapMs));
    qInfo("peak RSS delta: %lld MB", static_cast<long long>(ours.peakRssDeltaKb >> 10));

    // Egregious breaches only; the recorded numbers above are the budget.
    QVERIFY2(ours.firstStatementMs >= 0 && ours.firstStatementMs < 5000,
             qPrintable(QStringLiteral("first statement after %1 ms").arg(ours.firstStatementMs)));
    QVERIFY2(ours.worstGapMs < 2000, qPrintable(QStringLiteral("gap %1 ms").arg(ours.worstGapMs)));
    QVERIFY2(ours.peakRssDeltaKb < 600 * 1024,
             qPrintable(QStringLiteral("RSS grew by %1 MB").arg(ours.peakRssDeltaKb >> 10)));
}

void TestScriptBudgets::twoMillisecondsOfLatency() {
    const db::ConnectionConfig direct = test::configFromDsn();
    QThread proxyThread;
    auto* proxy = new LatencyProxy(direct.host, direct.port, 1);
    proxy->moveToThread(&proxyThread);
    QObject::connect(&proxyThread, &QThread::finished, proxy, &QObject::deleteLater);
    proxyThread.start();
    quint16 proxyPort = 0;
    QMetaObject::invokeMethod(
        proxy, [&] { proxyPort = proxy->listen(); }, Qt::BlockingQueuedConnection);
    QVERIFY(proxyPort != 0);

    db::ConnectionConfig target = direct;
    target.host = QStringLiteral("127.0.0.1");
    target.port = proxyPort;

    const QString path =
        writeFile(m_directory, QStringLiteral("latency.sql"), fixture(kLatencyStatements));
    const Measured ours = runAndMeasure(path, target, db::ScriptMode::Commit);
    const qint64 reference = psqlMs(m_directory, path, target.host, target.port);
    proxyThread.quit();
    proxyThread.wait();

    QVERIFY2(ours.finished, "the run did not finish");
    QCOMPARE(ours.summary.outcome, db::ScriptOutcome::Committed);
    qInfo("with 2 ms round trips, %d statements: bazashi %lld ms, psql -1 -f %lld ms%s",
          kLatencyStatements,
          static_cast<long long>(ours.runMs),
          static_cast<long long>(reference),
          reference < 0 ? " (psql not available)" : "");
    if (reference > 0) {
        qInfo("psql / bazashi: %.1fx",
              static_cast<double>(reference) / static_cast<double>(ours.runMs));
        // psql pays one round trip per statement; a pipeline should not. Even
        // a loaded runner keeps that difference this wide.
        QVERIFY2(
            reference > ours.runMs,
            qPrintable(QStringLiteral("bazashi %1 ms, psql %2 ms").arg(ours.runMs).arg(reference)));
    }
}

void TestScriptBudgets::cancelRollsBackPromptly() {
    const QByteArray sql = fixture(100) + "SELECT pg_sleep(30);\n" + fixture(100);
    const QString path = writeFile(m_directory, QStringLiteral("cancel.sql"), sql);
    QElapsedTimer sinceCancel;
    const Measured ours = runAndMeasure(
        path, test::configFromDsn(), db::ScriptMode::Commit, [&sinceCancel](ScriptRun& run) {
            // Late enough for pg_sleep to be running.
            QTimer::singleShot(300, &run, [&sinceCancel, &run] {
                sinceCancel.start();
                run.cancel();
            });
        });
    QVERIFY(ours.finished);
    QCOMPARE(ours.summary.outcome, db::ScriptOutcome::Cancelled);
    QVERIFY(sinceCancel.isValid());
    const qint64 ms = sinceCancel.elapsed();
    qInfo("cancel to rolled back: %lld ms", static_cast<long long>(ms));
    QCOMPARE(rowCount(), 0);
    QVERIFY2(ms < 10000, qPrintable(QStringLiteral("%1 ms").arg(ms)));
}

BAZASHI_INTEGRATION_MAIN(TestScriptBudgets)
#include "tst_scriptbudgets.moc"
