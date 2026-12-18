// SPDX-License-Identifier: GPL-3.0-or-later
//
// What scrolling a result costs when one column holds long values.
//
// The shape is a real one: an activity table whose `result` column is a JSON
// document of many kilobytes, beside a handful of short columns, read a page
// of 500 rows at a time. Every scroll step repaints the visible rows, so
// whatever the model, the view and the style do per cell is paid once per
// visible cell per step -- and a long value makes "per cell" expensive in a way
// a fixture of short strings never shows.
//
// No server: the chunks are built directly, the way the session builds them.
// The grid is themed the way the application themes it, through the
// application's style and stylesheet, because that is where per-cell work
// hides.

#include <QApplication>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QScrollBar>
#include <QTest>

#include <algorithm>
#include <memory>

#include "db/api/ResultChunk.h"
#include "support/TestSupport.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/Theme.h"

using namespace bazashi;

namespace {

constexpr int kRows = 500;
constexpr int kLongValueBytes = 20 * 1024;
constexpr int kWidth = 1600;
constexpr int kHeight = 900;

QList<db::ColumnMeta> columns() {
    QList<db::ColumnMeta> metas;
    for (const char* name : {"id", "status", "started_at", "result", "attempts"}) {
        db::ColumnMeta meta;
        meta.name = QString::fromLatin1(name);
        metas.append(meta);
    }
    return metas;
}

/// A pretty-printed JSON document of about `bytes`, different for every row,
/// with a newline and indentation between every element -- the way `json`
/// (unlike `jsonb`) keeps what the application wrote.
QByteArray longJson(int row, int bytes) {
    QByteArray text = "{\n  \"events\": [\n";
    int event = 0;
    while (text.size() < bytes) {
        text += "    {\"ac_event_id\": " + QByteArray::number(57774734 + (row * 1000) + event) +
                ", \"kind\": \"card.corner.updated\", \"actor\": \"worker-" +
                QByteArray::number(event % 7) +
                "\", \"payload\": {\"before\": \"open\", \"after\": \"closed\"}},\n";
        ++event;
    }
    text += "    {}\n  ]\n}";
    return text;
}

db::ResultChunkPtr page(bool longValues) {
    auto chunk = std::make_shared<db::ResultChunk>(5);
    chunk->reserve(kRows, static_cast<std::size_t>(kRows) * (kLongValueBytes + 256));
    const auto append = [&chunk](const QByteArray& value) {
        chunk->appendValue(value.constData(), static_cast<int>(value.size()), false);
    };
    for (int row = 0; row < kRows; ++row) {
        append(QByteArray::number(1000000 + row));
        append(row % 3 == 0 ? "failed" : "succeeded");
        append("2026-12-18 12:" + QByteArray::number(10 + (row % 50)) + ":07.123456+04");
        append(longValues ? longJson(row, kLongValueBytes)
                          : QByteArray(R"JSON({"events": []})JSON"));
        append(QByteArray::number(row % 4));
    }
    return chunk;
}

struct ScrollTiming {
    double msPerStep = 0;
    double worstStepMs = 0;
    int steps = 0;
    qint64 fitMs = 0;
};

/// One page in a themed grid, scrolled top to bottom a wheel notch at a time,
/// each step painted synchronously so the time is the paint and not a guess
/// about when the event loop got round to it.
ScrollTiming scrollThrough(bool longValues) {
    ui::ResultTableModel model;
    ui::ResultGrid grid;
    grid.applyTheme();
    grid.setModel(&model);
    grid.resize(kWidth, kHeight);
    grid.show();
    QTest::qWait(20);

    model.beginResult(columns());
    model.appendChunk(page(longValues));
    model.endResult({});

    ScrollTiming timing;
    QElapsedTimer fit;
    fit.start();
    grid.fitColumnsOnce();
    timing.fitMs = fit.elapsed();

    QScrollBar* bar = grid.verticalScrollBar();
    // One wheel notch: three rows.
    const int step = 3 * grid.verticalHeader()->defaultSectionSize();
    bar->setValue(0);
    grid.viewport()->repaint();

    QElapsedTimer total;
    total.start();
    while (bar->value() < bar->maximum()) {
        QElapsedTimer one;
        one.start();
        bar->setValue(bar->value() + step);
        grid.viewport()->repaint();
        timing.worstStepMs = std::max(timing.worstStepMs, one.nsecsElapsed() / 1e6);
        ++timing.steps;
    }
    timing.msPerStep = timing.steps > 0 ? (total.nsecsElapsed() / 1e6) / timing.steps : 0;
    return timing;
}

} // namespace

class TestResultScroll : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void scrollingLongValuesMeetsItsBudget();
};

void TestResultScroll::initTestCase() {
    // The application's style and sheet, on qApp, the way main() installs
    // them: a grid tested without them is not the grid the user scrolls.
    ui::ThemeManager::shared().apply();
}

void TestResultScroll::scrollingLongValuesMeetsItsBudget() {
    const ScrollTiming shortValues = scrollThrough(false);
    const ScrollTiming longValues = scrollThrough(true);

    qInfo("short values: %.2f ms per scroll step (worst %.2f ms, %d steps), fit %lld ms",
          shortValues.msPerStep,
          shortValues.worstStepMs,
          shortValues.steps,
          static_cast<long long>(shortValues.fitMs));
    qInfo("%d KB values: %.2f ms per scroll step (worst %.2f ms, %d steps), fit %lld ms",
          kLongValueBytes / 1024,
          longValues.msPerStep,
          longValues.worstStepMs,
          longValues.steps,
          static_cast<long long>(longValues.fitMs));

    QVERIFY2(longValues.steps > 50, "the grid barely scrolled, so this measured nothing");

    // Deliberately loose: a frame is 16 ms, and this fails only at a second a
    // step, which nobody could scroll through. The recorded number is the
    // point; docs/07-performance-budgets.md has the reference.
    QVERIFY2(longValues.msPerStep < 1000.0,
             qPrintable(QStringLiteral("a scroll step cost %1 ms").arg(longValues.msPerStep)));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestResultScroll testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_resultscroll.moc"
