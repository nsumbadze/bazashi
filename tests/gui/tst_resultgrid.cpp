// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a selected cell in the result grid looks like.
//
// Selection used to be painted with `rgba(accent, 70)`. A translucent fill
// composites against whatever is beneath it, and what is beneath it is the
// same fill from the last repaint: a selected cell is 27% accent once, 47%
// twice, and in a window that repaints while the pointer crosses it, the
// accent flat out. Selecting a column -- which is what clicking a header does
// -- filled the grid with the brightest colour in the palette, and the text,
// correctly painted in the theme's foreground, washed into it.
//
// So the property worth testing is not "one render looks right". It is that
// the colour does not depend on what is already underneath it, which is the
// difference between a fill that converges on the accent and one that does
// not.
//
// And how wide a column is when the grid first fits it: wide enough to read a
// long value, never so narrow that a one-character value is a sliver.

#include <QApplication>
#include <QHeaderView>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QStandardItemModel>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/ResultGrid.h"
#include "ui/Theme.h"

using namespace bazashi::ui;

namespace {

constexpr int kWidth = 400;
constexpr int kHeight = 150;

QStandardItemModel* rows(QObject* parent) {
    auto* model = new QStandardItemModel(5, 2, parent);
    model->setHorizontalHeaderLabels({QStringLiteral("name"), QStringLiteral("attribute_type")});
    for (int row = 0; row < 5; ++row) {
        model->setItem(row, 0, new QStandardItem(QStringLiteral("{\"en\": null}")));
        model->setItem(row, 1, new QStandardItem(QStringLiteral("text")));
    }
    return model;
}

QImage paint(ResultGrid& grid) {
    QImage image(kWidth, kHeight, QImage::Format_ARGB32);
    image.fill(ThemeManager::shared().palette().background);
    QPainter painter(&image);
    grid.render(&painter, QPoint(0, 0), QRegion(0, 0, kWidth, kHeight));
    painter.end();
    return image;
}

int distance(QRgb pixel, const QColor& colour) {
    return qAbs(qRed(pixel) - colour.red()) + qAbs(qGreen(pixel) - colour.green()) +
           qAbs(qBlue(pixel) - colour.blue());
}

int pixelsNear(const QImage& image, const QColor& colour) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (distance(image.pixel(x, y), colour) <= 12) {
                ++count;
            }
        }
    }
    return count;
}

/// The colour most of a selected column is painted in.
QRgb selectionFill(ResultGrid& grid) {
    const QImage image = paint(grid);
    QHash<QRgb, int> counts;
    for (int y = 40; y < kHeight - 10; ++y) {
        for (int x = 30; x < 140; ++x) {
            counts[image.pixel(x, y) | 0xFF000000U] += 1;
        }
    }
    QRgb winner = 0;
    int most = 0;
    for (auto it = counts.constBegin(); it != counts.constEnd(); ++it) {
        if (it.value() > most) {
            most = it.value();
            winner = it.key();
        }
    }
    return winner;
}

ResultGrid* selectedGrid(QObject* parent, const QColor& underneath) {
    auto* grid = new ResultGrid;
    grid->setParent(qobject_cast<QWidget*>(parent));
    grid->setModel(rows(grid));
    // What the base style fills a selected cell with before the sheet gets to
    // it. Set per grid so the two disagree about it.
    QPalette beneath = grid->palette();
    beneath.setColor(QPalette::Highlight, underneath);
    grid->setPalette(beneath);
    grid->applyTheme();
    grid->resize(kWidth, kHeight);
    grid->fitColumnsOnce();
    grid->selectColumn(0);
    return grid;
}

/// A grid fitted over one row of `values`, under `headers`.
ResultGrid* fittedGrid(QWidget* parent, const QStringList& headers, const QStringList& values) {
    auto* grid = new ResultGrid(parent);
    auto* model = new QStandardItemModel(1, static_cast<int>(headers.size()), grid);
    model->setHorizontalHeaderLabels(headers);
    for (int column = 0; column < values.size(); ++column) {
        model->setItem(0, column, new QStandardItem(values.at(column)));
    }
    grid->setModel(model);
    grid->resize(1600, 300);
    grid->fitColumnsOnce();
    return grid;
}

} // namespace

class TestResultGrid : public QObject {
    Q_OBJECT

private slots:
    void init();

    void noFillAViewLeavesOnTheScreenIsTranslucent();
    void theSelectionColourDoesNotDependOnWhatIsUnderneathIt();
    void aSelectedColumnIsNeverABlockOfTheAccent();
    void aSelectedCellIsStillVisiblySelected();

    void aLongValueGetsAWideColumnUpToTheCap();
    void aShortColumnIsStillWideEnoughToRead();
    void aFittedColumnHasRoomBeyondItsContents();

private:
    QWidget m_parent;
};

void TestResultGrid::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    // Pinned so the machine's own theme does not decide what this asserts.
    ThemeManager::shared().setForcedPalette(std::nullopt);
    ThemeManager::shared().setThemeName(QStringLiteral(":hackerman"));
}

void TestResultGrid::noFillAViewLeavesOnTheScreenIsTranslucent() {
    // The whole class of defect in one assertion, rather than the two cases
    // that happened to be reported.
    //
    // A translucent fill on an item view composites with whatever is beneath
    // it, and on the next repaint that is itself. Anything a view *keeps* on
    // the screen -- a selected row, a hovered row, a hovered selected row --
    // therefore climbs towards the colour it is made of until it gets there.
    // Selection did this first; hover then did it again on top of the fix.
    //
    // A button's hover is not covered and should not be: it lasts a moment
    // and has to sit on whatever strip the button is on.
    static const QRegularExpression fill(
        QStringLiteral("(QTableView|QTreeView|QListView)::(item|branch)[^,{]*\\{([^}]*)\\}"));

    // Every palette that ships: each bundled Omarchy theme, plus the two
    // behind "Always dark" and "Always light".
    QList<Palette> palettes{ThemeManager::builtInDark(), ThemeManager::builtInLight()};
    for (const ThemeManager::ThemeChoice& choice : ThemeManager::builtInThemes()) {
        const std::optional<Palette> palette = ThemeManager::builtInPalette(choice.name);
        QVERIFY2(palette.has_value(), qPrintable(choice.name));
        palettes.append(*palette);
    }
    QVERIFY(palettes.size() > 2);
    for (const Palette& palette : palettes) {
        const QString sheet = ThemeManager::styleSheetFor(palette);
        QRegularExpressionMatchIterator rules = fill.globalMatch(sheet);
        int checked = 0;
        while (rules.hasNext()) {
            const QRegularExpressionMatch rule = rules.next();
            const QString body = rule.captured(3);
            if (!body.contains(QStringLiteral("background"))) {
                continue;
            }
            ++checked;
            QVERIFY2(!body.contains(QStringLiteral("rgba(")),
                     qPrintable(QStringLiteral("translucent fill in `%1`").arg(rule.captured(0))));
        }
        QVERIFY2(checked >= 4,
                 qPrintable(QStringLiteral("only %1 item-view fills found; the pattern has "
                                           "stopped matching the sheet it is meant to check")
                                .arg(checked)));
    }
}

void TestResultGrid::theSelectionColourDoesNotDependOnWhatIsUnderneathIt() {
    // A translucent fill is a fill that has not decided what colour it is. The
    // two grids differ only in what the base style puts down first; if that
    // changes what the user sees, the fill is see-through -- and the thing it
    // most often sees through to is its own previous repaint.
    const Palette& palette = ThemeManager::shared().palette();
    ResultGrid* overDark = selectedGrid(&m_parent, palette.selectionBackground);
    ResultGrid* overAccent = selectedGrid(&m_parent, palette.accent);

    QCOMPARE(QColor(selectionFill(*overAccent)), QColor(selectionFill(*overDark)));
}

void TestResultGrid::aSelectedColumnIsNeverABlockOfTheAccent() {
    const Palette& palette = ThemeManager::shared().palette();
    ResultGrid* grid = selectedGrid(&m_parent, palette.accent);

    const int accentPixels = pixelsNear(paint(*grid), palette.accent);
    QVERIFY2(accentPixels < 200,
             qPrintable(QStringLiteral("%1 pixels are the accent itself; selection should be a "
                                       "colour mixed towards it, not the colour")
                            .arg(accentPixels)));
}

void TestResultGrid::aSelectedCellIsStillVisiblySelected() {
    // The other half of it: a selection nobody can see is worse than one that
    // is too loud.
    const Palette& palette = ThemeManager::shared().palette();
    auto* grid = new ResultGrid(&m_parent);
    grid->setModel(rows(grid));
    grid->applyTheme();
    grid->resize(kWidth, kHeight);
    grid->fitColumnsOnce();

    const int before = pixelsNear(paint(*grid), palette.background);
    grid->selectColumn(0);
    const int after = pixelsNear(paint(*grid), palette.background);

    QVERIFY2(before - after > 1000,
             qPrintable(
                 QStringLiteral("selecting a column changed only %1 pixels").arg(before - after)));
}

void TestResultGrid::aLongValueGetsAWideColumnUpToTheCap() {
    // What was reported: a JSON value cut off after 320 px on a screen with
    // room for far more of it.
    const QString json = QStringLiteral("{\"events\": [{\"ac_event_id\": 57774734, \"ac_kind\": "
                                        "\"page_view\"}, {\"ac_event_id\": 57774735, "
                                        "\"ac_kind\": \"click\"}, {\"ac_event_id\": 57774736, "
                                        "\"ac_kind\": \"scroll\"}]}");
    ResultGrid* grid = fittedGrid(&m_parent, {QStringLiteral("payload")}, {json});

    constexpr int kOldCap = 320;
    QVERIFY2(grid->fontMetrics().horizontalAdvance(json) > ResultGrid::kMaxFittedColumnWidth,
             "the value must be longer than the cap, or this tests nothing");
    QVERIFY2(grid->columnWidth(0) > kOldCap,
             qPrintable(QStringLiteral("a long value got only %1 px").arg(grid->columnWidth(0))));
    QCOMPARE(grid->columnWidth(0), ResultGrid::kMaxFittedColumnWidth);
}

void TestResultGrid::aShortColumnIsStillWideEnoughToRead() {
    ResultGrid* grid = fittedGrid(&m_parent, {QStringLiteral("id")}, {QStringLiteral("1")});

    QVERIFY2(grid->columnWidth(0) >= ResultGrid::kMinFittedColumnWidth,
             qPrintable(QStringLiteral("an id column got only %1 px").arg(grid->columnWidth(0))));
    // And still no narrower than its header asks for.
    QVERIFY(grid->columnWidth(0) >= grid->horizontalHeader()->sectionSizeHint(0));
}

void TestResultGrid::aFittedColumnHasRoomBeyondItsContents() {
    // Neither capped nor at the minimum: the padding is the only thing that
    // can put clear space after the text.
    const QString text = QStringLiteral("a value of moderate length");
    ResultGrid* grid = fittedGrid(&m_parent, {QStringLiteral("note")}, {text});

    // sizeHintForColumn is protected in QTableView and public in its base.
    const auto* view = static_cast<const QAbstractItemView*>(grid);
    const int content =
        qMax(view->sizeHintForColumn(0), grid->horizontalHeader()->sectionSizeHint(0));
    QVERIFY(content + ResultGrid::kColumnPadding < ResultGrid::kMaxFittedColumnWidth);
    QVERIFY(content + ResultGrid::kColumnPadding > ResultGrid::kMinFittedColumnWidth);
    QCOMPARE(grid->columnWidth(0), content + ResultGrid::kColumnPadding);
}

QTEST_MAIN(TestResultGrid)
#include "tst_resultgrid.moc"
