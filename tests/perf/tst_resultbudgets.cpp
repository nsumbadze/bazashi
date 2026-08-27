// SPDX-License-Identifier: GPL-3.0-or-later
//
// The numbers in docs/07-performance-budgets.md, measured rather than asserted
// in a design document. Thresholds here are deliberately generous: a shared CI
// runner can miss a tight deadline with no product regression whatsoever, and a
// budget that fails randomly gets disabled by the third person who sees it.
// Every measurement is printed, so a regression from 40 ms to 4 s is visible in
// the trend even when neither run failed.

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTableView>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <new>

#include "PgSessionHarness.h"
#include "PgTestFixture.h"
#include "db/api/ResultChunk.h"
#include "support/TestSupport.h"
#include "ui/ResultTableModel.h"

using namespace bazashi;

namespace {

/// Counts heap allocations while it is switched on.
///
/// Scoped deliberately narrowly: the budget is defined as allocations performed
/// by the chunk builder in steady state, excluding first-result metadata and
/// anything Qt or libpq does. A counter measuring the whole world would measure
/// nothing useful.
std::atomic<int>& allocationCounter() {
    static std::atomic<int> counter{0};
    return counter;
}

std::atomic<bool>& allocationCountingEnabled() {
    static std::atomic<bool> enabled{false};
    return enabled;
}

qint64 fieldFromProcStatus(const char* prefix) {
    QFile status(QStringLiteral("/proc/self/status"));
    if (!status.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return -1;
    }

    // Looping on atEnd() would read nothing at all: procfs reports a size of
    // zero, and QFile::atEnd() believes it. This silently reported an RSS delta
    // of 0 MB -- a budget that measured nothing and passed every time.
    while (true) {
        const QByteArray line = status.readLine();
        if (line.isEmpty()) {
            return -1;
        }
        if (line.startsWith(prefix)) {
            return QString::fromLatin1(line)
                .remove(QString::fromLatin1(prefix))
                .remove(QStringLiteral("kB"))
                .trimmed()
                .toLongLong();
        }
    }
}

/// Resident set size in kilobytes, from the kernel rather than from a guess
/// about what the allocator did.
qint64 currentRssKb() {
    return fieldFromProcStatus("VmRSS:");
}

qint64 peakRssKb() {
    return fieldFromProcStatus("VmHWM:");
}

} // namespace

void* operator new(std::size_t size) {
    if (allocationCountingEnabled().load(std::memory_order_relaxed)) {
        allocationCounter().fetch_add(1, std::memory_order_relaxed);
    }
    void* memory = std::malloc(size);
    if (memory == nullptr) {
        throw std::bad_alloc();
    }
    return memory;
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t /*size*/) noexcept {
    std::free(memory);
}

class TestResultBudgets : public QObject {
    Q_OBJECT

private slots:
    void chunkBuildingStaysWithinItsAllocationBudget();
    void largeResultMeetsItsBudgets();
};

void TestResultBudgets::chunkBuildingStaysWithinItsAllocationBudget() {
    // No database involved. The budget is about the chunk builder, so that is
    // all this measures: one arena, one cell vector, one chunk object.
    constexpr int kRows = 2000;
    constexpr int kColumns = 10;
    const QByteArray value(40, 'x');

    allocationCounter().store(0);
    allocationCountingEnabled().store(true);

    {
        auto chunk = std::make_shared<db::ResultChunk>(kColumns);
        chunk->reserve(kRows, static_cast<std::size_t>(kRows) * kColumns * 48);
        for (int row = 0; row < kRows; ++row) {
            for (int column = 0; column < kColumns; ++column) {
                chunk->appendValue(value.constData(), static_cast<int>(value.size()), false);
            }
        }
        if (chunk->rowCount() != kRows) {
            allocationCountingEnabled().store(false);
            QFAIL("chunk did not accept every row");
        }
    }

    allocationCountingEnabled().store(false);
    const int allocations = allocationCounter().load();

    qInfo("chunk allocations for %d x %d cells: %d", kRows, kColumns, allocations);
    // Three: the arena, the cell vector, and the object make_shared produces.
    // A little headroom, because make_shared's exact allocation count is an
    // implementation detail rather than a promise.
    QVERIFY2(allocations <= 4,
             qPrintable(QStringLiteral("%1 allocations, budget 4").arg(allocations)));
}

void TestResultBudgets::largeResultMeetsItsBudgets() {
    constexpr int kRows = 200000;

    test::SessionHarness harness;
    QVERIFY2(harness.open(), qPrintable(harness.openError().message()));

    ui::ResultTableModel model;
    QTableView view;
    view.setModel(&model);
    view.resize(1200, 800);
    view.show();
    QTest::qWait(50);

    const int widgetsBefore = static_cast<int>(QApplication::allWidgets().size());
    const qint64 rssBefore = currentRssKb();
    QVERIFY2(rssBefore > 0, "could not read VmRSS; the memory budget would measure nothing");

    // A 16 ms heartbeat, watching for the event loop being held hostage. This
    // is the measurement that would catch an unbounded conversion loop, which
    // is exactly what the activation budget inside PgSession exists to prevent.
    QElapsedTimer sinceLastBeat;
    sinceLastBeat.start();
    qint64 worstBeatGapMs = 0;
    QTimer heartbeat;
    heartbeat.setInterval(16);
    QObject::connect(&heartbeat, &QTimer::timeout, &view, [&] {
        worstBeatGapMs = std::max(worstBeatGapMs, sinceLastBeat.restart());
    });
    heartbeat.start();

    QElapsedTimer sinceExecute;
    qint64 firstRowsPaintedMs = -1;
    bool pointerIdentityHeld = true;

    QObject::connect(
        &harness.session(),
        &db::pg::PgSession::resultStarted,
        &model,
        [&](quint64, const QList<db::ColumnMeta>& columns) { model.beginResult(columns); });

    QObject::connect(&harness.session(),
                     &db::pg::PgSession::rowsChunk,
                     &model,
                     [&](quint64, const db::ResultChunkPtr& chunk) {
                         const db::ResultChunk* emitted = chunk.get();
                         const int firstRow = model.rowCount();
                         model.appendChunk(chunk);
                         // Zero payload copies, checked structurally: the model
                         // serves rows from the very object the session emitted.
                         if (model.chunkForRow(firstRow) != emitted) {
                             pointerIdentityHeld = false;
                         }
                         if (firstRowsPaintedMs < 0) {
                             view.viewport()->repaint();
                             firstRowsPaintedMs = sinceExecute.elapsed();
                         }
                     });

    sinceExecute.start();
    const quint64 id = harness.start(QStringLiteral("SELECT * FROM app.wide_rows(%1)").arg(kRows));
    const auto outcome = harness.await(id, 180000);
    const qint64 totalMs = sinceExecute.elapsed();

    heartbeat.stop();

    QVERIFY2(outcome.finished, "the query did not finish within the timeout");
    QCOMPARE(outcome.summary.state, db::ResultState::Complete);
    QCOMPARE(model.rowCount(), kRows);

    const qint64 rssDeltaMb = (currentRssKb() - rssBefore) / 1024;
    const int widgetsCreated = static_cast<int>(QApplication::allWidgets().size()) - widgetsBefore;

    qInfo("rows: %d in %lld ms across %d chunks",
          kRows,
          static_cast<long long>(totalMs),
          model.chunkCount());
    qInfo("first rows painted: %lld ms", static_cast<long long>(firstRowsPaintedMs));
    qInfo("worst event-loop gap: %lld ms", static_cast<long long>(worstBeatGapMs));
    qInfo("RSS delta: %lld MB (peak %lld MB)",
          static_cast<long long>(rssDeltaMb),
          static_cast<long long>(peakRssKb() / 1024));
    qInfo("widgets created by the view: %d", widgetsCreated);

    // Assertions, all deliberately loose. The recorded numbers above are the
    // point; these only catch a collapse.
    QVERIFY2(pointerIdentityHeld, "a chunk was copied on its way to the model");
    QVERIFY2(widgetsCreated < 50,
             qPrintable(QStringLiteral("%1 widgets for %2 rows -- per-cell widgets?")
                            .arg(widgetsCreated)
                            .arg(kRows)));
    QVERIFY2(firstRowsPaintedMs >= 0 && firstRowsPaintedMs < 15000,
             qPrintable(QStringLiteral("first rows took %1 ms").arg(firstRowsPaintedMs)));
    QVERIFY2(worstBeatGapMs < 2000,
             qPrintable(QStringLiteral("event loop stalled for %1 ms").arg(worstBeatGapMs)));
    QVERIFY2(rssDeltaMb < 1500, qPrintable(QStringLiteral("RSS grew by %1 MB").arg(rssDeltaMb)));
}

int main(int argc, char** argv) {
    if (!bazashi::test::hasPostgres()) {
        std::fputs("SKIP: BAZASHI_TEST_PG_DSN is not set.\n", stderr);
        return 77;
    }
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestResultBudgets testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_resultbudgets.moc"
