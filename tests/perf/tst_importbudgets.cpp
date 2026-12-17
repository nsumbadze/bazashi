// SPDX-License-Identifier: GPL-3.0-or-later
//
// CSV import budget: a file generated here at run time, imported through COPY
// and, for reference, through the multi-row INSERT batches the importer used
// before. Every number is recorded; only an egregious breach fails
// (docs/07-performance-budgets.md).

#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <memory>

#include "PgTestFixture.h"
#include "app/Connection.h"
#include "app/CsvImportSource.h"
#include "db/pg/PgRowImport.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

constexpr auto kTable = "import_perf";
constexpr int kRows = 100000;
/// What the INSERT importer sent per statement.
constexpr int kInsertBatch = 500;

QByteArray fixture(int rows) {
    QByteArray csv = "id,name,amount,joined\n";
    csv.reserve(qsizetype{rows} * 48);
    for (int i = 1; i <= rows; ++i) {
        csv += QByteArray::number(i) + ",customer number " + QByteArray::number(i) + "," +
               QByteArray::number(i % 10000) + ".25,2024-0" + QByteArray::number(1 + (i % 9)) +
               "-1" + QByteArray::number(i % 10) + "\n";
    }
    return csv;
}

std::shared_ptr<app::CsvImportSource> sourceOver(const QString& path) {
    auto device = std::make_unique<QFile>(path);
    if (!device->open(QIODevice::ReadOnly)) {
        return nullptr;
    }
    return std::make_shared<app::CsvImportSource>(
        std::move(device), ',', /*hasHeader=*/true, QList<int>{0, 1, 2, 3});
}

db::ImportTarget target() {
    return db::ImportTarget{.schema = QStringLiteral("app"),
                            .relation = QLatin1String(kTable),
                            .columns = {QStringLiteral("id"),
                                        QStringLiteral("name"),
                                        QStringLiteral("amount"),
                                        QStringLiteral("joined")}};
}

/// The longest the event loop went without running a 1 ms timer: what the
/// interface would have felt while the import ran on its thread.
class GapMeter {
public:
    GapMeter() {
        m_timer.setInterval(1);
        QObject::connect(&m_timer, &QTimer::timeout, [this] {
            if (m_last.isValid()) {
                m_worst = std::max(m_worst, m_last.restart());
            } else {
                m_last.start();
            }
        });
        m_timer.start();
    }
    [[nodiscard]] qint64 worstMs() const { return m_worst; }

private:
    QTimer m_timer;
    QElapsedTimer m_last;
    qint64 m_worst = 0;
};

} // namespace

class TestImportBudgets : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void copyAgainstInsertBatches();

private:
    std::unique_ptr<app::Connection> open();
    db::CommandSummary run(app::Connection& connection, const QString& sql);
    QString scalar(app::Connection& connection, const QString& sql);
    qint64 insertBaselineMs(app::Connection& connection, const QString& path);

    QTemporaryDir m_directory;
};

std::unique_ptr<app::Connection> TestImportBudgets::open() {
    auto connection = std::make_unique<app::Connection>(test::configFromDsn());
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    return test::waitForCount(opened, 1, 15000) ? std::move(connection) : nullptr;
}

db::CommandSummary TestImportBudgets::run(app::Connection& connection, const QString& sql) {
    QSignalSpy finished(&connection, &app::Connection::resultFinished);
    const quint64 id = connection.executeBound(sql, {});
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 120000) {
        for (const QList<QVariant>& arguments : finished) {
            if (arguments.at(0).toULongLong() == id) {
                return arguments.at(1).value<db::CommandSummary>();
            }
        }
        QTest::qWait(1);
    }
    return {};
}

QString TestImportBudgets::scalar(app::Connection& connection, const QString& sql) {
    QString value;
    auto binding = QObject::connect(
        &connection,
        &app::Connection::rowsChunk,
        &connection,
        [&value](quint64, const db::ResultChunkPtr& chunk) { value = chunk->value(0, 0).text; });
    run(connection, sql);
    QObject::disconnect(binding);
    return value;
}

void TestImportBudgets::init() {
    QVERIFY(m_directory.isValid());
    auto connection = open();
    QVERIFY(connection);
    run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.%1").arg(QLatin1String(kTable)));
    QVERIFY(!run(*connection,
                 QStringLiteral("CREATE TABLE app.%1 (id int PRIMARY KEY, name text, amount "
                                "numeric, joined date)")
                     .arg(QLatin1String(kTable)))
                 .error.isError());
}

void TestImportBudgets::cleanup() {
    if (auto connection = open()) {
        run(*connection, QStringLiteral("DROP TABLE IF EXISTS app.%1").arg(QLatin1String(kTable)));
    }
}

qint64 TestImportBudgets::insertBaselineMs(app::Connection& connection, const QString& path) {
    const std::shared_ptr<app::CsvImportSource> source = sourceOver(path);
    if (!source) {
        return -1;
    }
    QElapsedTimer timer;
    timer.start();
    if (run(connection, QStringLiteral("BEGIN")).error.isError()) {
        return -1;
    }
    QList<db::ImportRow> rows;
    while (source->nextBatch(kInsertBatch, rows) && !rows.isEmpty()) {
        const db::ImportPlan plan = db::pg::planImport(target(), rows);
        rows.clear();
        QSignalSpy finished(&connection, &app::Connection::resultFinished);
        const quint64 id = connection.executeBound(plan.statement.sql, plan.statement.parameters);
        bool done = false;
        while (!done) {
            for (const QList<QVariant>& arguments : finished) {
                if (arguments.at(0).toULongLong() == id) {
                    if (arguments.at(1).value<db::CommandSummary>().error.isError()) {
                        run(connection, QStringLiteral("ROLLBACK"));
                        return -1;
                    }
                    done = true;
                }
            }
            if (!done) {
                QTest::qWait(0);
            }
        }
    }
    if (run(connection, QStringLiteral("COMMIT")).error.isError()) {
        return -1;
    }
    return timer.elapsed();
}

void TestImportBudgets::copyAgainstInsertBatches() {
    const QString path = m_directory.filePath(QStringLiteral("rows.csv"));
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray csv = fixture(kRows);
        QCOMPARE(file.write(csv), csv.size());
    }
    auto connection = open();
    QVERIFY(connection);

    QSignalSpy finished(connection.get(), &app::Connection::importFinished);
    QSignalSpy failed(connection.get(), &app::Connection::importFailed);
    const std::shared_ptr<app::CsvImportSource> source = sourceOver(path);
    QVERIFY(source);

    GapMeter gaps;
    QElapsedTimer timer;
    timer.start();
    QVERIFY(connection->importRows(target(), source));
    while (finished.isEmpty() && failed.isEmpty() && timer.elapsed() < 300000) {
        QTest::qWait(1);
    }
    const qint64 copyMs = timer.elapsed();
    QVERIFY2(failed.isEmpty(),
             failed.isEmpty() ? "" : qPrintable(failed.at(0).at(0).value<core::Error>().message()));
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.at(0).at(0).toLongLong(), qint64{kRows});
    QCOMPARE(scalar(*connection,
                    QStringLiteral("SELECT count(*) FROM app.%1").arg(QLatin1String(kTable))),
             QString::number(kRows));
    const qint64 worstGap = gaps.worstMs();

    run(*connection, QStringLiteral("TRUNCATE app.%1").arg(QLatin1String(kTable)));
    const qint64 insertMs = insertBaselineMs(*connection, path);
    QVERIFY2(insertMs > 0, "the INSERT baseline failed");

    qInfo("fixture: %d rows, %lld KB", kRows, static_cast<long long>(QFile(path).size() >> 10));
    qInfo("COPY import: %lld ms", static_cast<long long>(copyMs));
    qInfo("INSERT batches of %d: %lld ms", kInsertBatch, static_cast<long long>(insertMs));
    qInfo("INSERT / COPY: %.2f (budget: at least 5)",
          static_cast<double>(insertMs) / static_cast<double>(std::max<qint64>(1, copyMs)));
    qInfo("worst event-loop gap during COPY: %lld ms", static_cast<long long>(worstGap));

    // Egregious only: COPY slower than what it replaced, or an interface that
    // froze for seconds.
    QVERIFY2(copyMs < insertMs,
             qPrintable(QStringLiteral("COPY %1 ms, INSERT %2 ms").arg(copyMs).arg(insertMs)));
    QVERIFY2(worstGap < 2000, qPrintable(QStringLiteral("gap %1 ms").arg(worstGap)));
}

BAZASHI_INTEGRATION_MAIN(TestImportBudgets)
#include "tst_importbudgets.moc"
