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
// long value, never so narrow that a one-character value is a sliver -- and
// that another page of the same result keeps whatever widths it had.

#include <QApplication>
#include <QHeaderView>
#include <QImage>
#include <QPainter>
#include <QProxyStyle>
#include <QRegularExpression>
#include <QStandardItemModel>
#include <QStyleFactory>
#include <QStyleOptionViewItem>
#include <QTest>

#include <memory>

#include "app/ColumnFacts.h"
#include "db/api/ResultChunk.h"
#include "support/TestSupport.h"
#include "ui/ExportRunner.h"
#include "ui/GridHeader.h"
#include "ui/ResultCellDelegate.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/Theme.h"

using namespace bazashi;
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

/// Remembers the text of every cell it is asked to draw: what the grid
/// actually paints, rather than what the model would say if asked.
class PaintedText : public QProxyStyle {
public:
    PaintedText()
        : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

    void drawControl(ControlElement element,
                     const QStyleOption* option,
                     QPainter* painter,
                     const QWidget* widget) const override {
        if (const auto* item = qstyleoption_cast<const QStyleOptionViewItem*>(option);
            element == CE_ItemViewItem && item != nullptr) {
            texts.insert(item->index.column(), item->text);
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }

    mutable QHash<int, QString> texts;
};

/// A pretty-printed JSON document of `lines` lines, the shape of a `json`
/// column that kept the application's newlines.
QString multiLineJson(int lines) {
    QString text = QStringLiteral("{\n  \"events\": [\n");
    for (int line = 0; line < lines; ++line) {
        text += QStringLiteral("    {\"ac_event_id\": %1, \"kind\": \"card.corner.updated\"},\n")
                    .arg(57774734 + line);
    }
    return text + QStringLiteral("    {}\n  ]\n}");
}

bazashi::db::ResultChunkPtr oneRow(const QString& id, const QString& value) {
    const QByteArray idBytes = id.toUtf8();
    const QByteArray valueBytes = value.toUtf8();
    auto chunk = std::make_shared<bazashi::db::ResultChunk>(2);
    chunk->reserve(1, static_cast<std::size_t>(idBytes.size() + valueBytes.size()));
    chunk->appendValue(idBytes.constData(), static_cast<int>(idBytes.size()), false);
    chunk->appendValue(valueBytes.constData(), static_cast<int>(valueBytes.size()), false);
    return chunk;
}

QList<bazashi::db::ColumnMeta> idAndResult() {
    bazashi::db::ColumnMeta id;
    id.name = QStringLiteral("id");
    bazashi::db::ColumnMeta result;
    result.name = QStringLiteral("result");
    return {id, result};
}

QList<db::ColumnMeta> pageColumns() {
    db::ColumnMeta id;
    id.name = QStringLiteral("id");
    db::ColumnMeta label;
    label.name = QStringLiteral("label");
    return {id, label};
}

db::ResultChunkPtr pageChunk() {
    auto chunk = std::make_shared<db::ResultChunk>(2);
    for (int row = 0; row < 5; ++row) {
        const QByteArray id = QByteArray::number(row + 1);
        const QByteArray label = "a label of some length " + id;
        chunk->appendValue(id.constData(), static_cast<int>(id.size()), false);
        chunk->appendValue(label.constData(), static_cast<int>(label.size()), false);
    }
    return chunk;
}

/// What QueryTab does for a chunk: append it, then fit -- once.
void deliver(ResultGrid& grid, ResultTableModel& model) {
    model.appendChunk(pageChunk());
    grid.fitColumnsOnce();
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
    void anotherPageKeepsTheColumnWidths();
    void headerFactsArePaintedFromTheModelsRoles();

    void aLongValueIsPaintedCutDownButReadInFull();
    void aShortValueIsPaintedWhole();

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

void TestResultGrid::aLongValueIsPaintedCutDownButReadInFull() {
    // Painting a cell lays out its whole text, so a 20 KB value cost a scroll
    // step 190 ms (tst_resultscroll). The grid paints only what a cell can
    // show -- and nothing that reads the value for real may get that cut.
    const QString value = multiLineJson(400);
    QVERIFY(value.size() > 20000);

    ResultTableModel model;
    model.beginResult(idAndResult());
    model.appendChunk(oneRow(QStringLiteral("1"), value));
    model.endResult({});

    auto* grid = new ResultGrid(&m_parent);
    PaintedText style;
    grid->setStyle(&style);
    grid->setModel(&model);
    grid->resize(1600, 300);
    grid->fitColumnsOnce();
    QImage image(grid->size(), QImage::Format_ARGB32);
    QPainter painter(&image);
    grid->render(&painter);
    painter.end();

    QVERIFY2(style.texts.contains(1), "the cell was never painted, so this checked nothing");
    const QString painted = style.texts.value(1);
    // A fitted column is at most 600 px: a few hundred characters overfill it.
    QVERIFY2(painted.size() < 1000,
             qPrintable(QStringLiteral("%1 characters painted").arg(painted.size())));
    QVERIFY(!painted.contains(QLatin1Char('\n')));
    // The start of the value, not the middle of it, and marked as cut.
    QVERIFY(painted.startsWith(QLatin1Char('{')));
    QVERIFY(painted.contains(QStringLiteral("\"events\"")));
    QVERIFY(painted.endsWith(QChar(0x2026)));

    // Every reader of the value gets all of it.
    const QModelIndex cell = model.index(0, 1);
    QCOMPARE(cell.data(Qt::DisplayRole).toString(), value); // Copy current cell, the cell menu
    QCOMPARE(cell.data(Qt::EditRole).toString(), value);    // in-place editing
    QCOMPARE(copySelection(model, {cell}, QString(), false), value); // Copy
    const QString insert = copySelection(model, {cell}, QStringLiteral("app.t"), false);
    QVERIFY(insert.contains(value)); // Copy as INSERT

    grid->setStyle(nullptr);
    delete grid;
}

void TestResultGrid::aShortValueIsPaintedWhole() {
    QFontMetrics metrics(QApplication::font());
    const QString plain = QStringLiteral("succeeded");
    QCOMPARE(ResultCellDelegate::shownText(plain, 200, metrics), plain);

    // A line break is marked, never cut: nothing is left out, so no ellipsis.
    const QString shown =
        ResultCellDelegate::shownText(QStringLiteral("one\r\ntwo\nthree"), 600, metrics);
    QVERIFY(!shown.contains(QLatin1Char('\n')));
    QVERIFY(!shown.contains(QLatin1Char('\r')));
    QVERIFY(!shown.contains(QChar(0x2026)));
    QCOMPARE(shown.size(), QStringLiteral("one two three").size());
}

void TestResultGrid::anotherPageKeepsTheColumnWidths() {
    // Changing the page size or pressing next reloads the result into the
    // same model: clear(), then beginResult() with the same columns. The
    // header drops its sections at the empty model in between, and the grid
    // had already fitted, so every column fell back to the default width --
    // the fitted ones and the one the user dragged alike.
    auto* grid = new ResultGrid(&m_parent);
    auto* model = new ResultTableModel(grid);
    grid->setModel(model);
    grid->resize(1200, 300);
    model->beginResult(pageColumns());
    deliver(*grid, *model);

    const int fitted = grid->columnWidth(0);
    const int dragged = grid->columnWidth(1) + 137;
    grid->setColumnWidth(1, dragged);
    QVERIFY(fitted != grid->horizontalHeader()->defaultSectionSize());

    // Reset straight into the same columns.
    model->beginResult(pageColumns());
    deliver(*grid, *model);
    QCOMPARE(grid->columnWidth(0), fitted);
    QCOMPARE(grid->columnWidth(1), dragged);

    // And by way of the empty model, which is what another page does.
    model->clear();
    model->beginResult(pageColumns());
    deliver(*grid, *model);
    QCOMPARE(grid->columnWidth(0), fitted);
    QCOMPARE(grid->columnWidth(1), dragged);

    // A new run fits afresh: the first chunk still wins over what was kept.
    model->clear();
    grid->resetFitState();
    model->beginResult(pageColumns());
    grid->resetFitState();
    deliver(*grid, *model);
    QCOMPARE(grid->columnWidth(0), fitted);
    QVERIFY(grid->columnWidth(1) != dragged);
    QCOMPARE(grid->columnWidth(1), dragged - 137);
}

void TestResultGrid::headerFactsArePaintedFromTheModelsRoles() {
    auto* grid = new ResultGrid(&m_parent);
    auto* model = new ResultTableModel(grid);
    grid->setModel(model);
    grid->resize(1200, 300);
    model->beginResult(pageColumns());
    deliver(*grid, *model);

    // Nothing known: the header is exactly what it was.
    QVERIFY(!model->headerData(0, Qt::Horizontal, ResultTableModel::kColumnTypeRole).isValid());
    QVERIFY(!model->headerData(0, Qt::Horizontal, Qt::ToolTipRole).isValid());
    const int plainHint = grid->columnHeader()->sectionSizeHint(1);

    app::ColumnFacts id;
    id.type = QStringLiteral("bigint");
    id.key.primary = true;
    app::ColumnFacts label;
    label.type = QStringLiteral("timestamp with time zone");
    label.key.references.append(QStringLiteral("app.<b>x</b>(id)"));

    // Facts for some other result's columns are refused, not misapplied.
    model->setColumnFacts({id});
    QVERIFY(model->columnFacts().isEmpty());

    model->setColumnFacts({id, label});
    QCOMPARE(model->headerData(0, Qt::Horizontal, ResultTableModel::kColumnTypeRole).toString(),
             QStringLiteral("bigint"));
    QCOMPARE(model->headerData(0, Qt::Horizontal, ResultTableModel::kColumnKeyRole).toInt(),
             static_cast<int>(app::KeyMark::Primary));
    QCOMPARE(model->headerData(1, Qt::Horizontal, ResultTableModel::kColumnKeyRole).toInt(),
             static_cast<int>(app::KeyMark::Foreign));
    // A name from the server is escaped before it reaches a tooltip.
    const QString tooltip = model->headerData(1, Qt::Horizontal, Qt::ToolTipRole).toString();
    QVERIFY2(!tooltip.contains(QStringLiteral("<b>")), qPrintable(tooltip));
    QVERIFY2(tooltip.contains(QStringLiteral("foreign key")), qPrintable(tooltip));
    // The display role stays the bare name, for copies and exports.
    QCOMPARE(model->headerData(1, Qt::Horizontal, Qt::DisplayRole).toString(),
             QStringLiteral("label"));

    // The type makes the header want more room -- not more height -- and a
    // column the fit sized grows to give it, within the cap.
    QVERIFY(grid->columnHeader()->sectionSizeHint(1) > plainHint);
    QVERIFY(grid->columnWidth(1) >=
            std::min(grid->columnHeader()->sectionSizeHint(1), ResultGrid::kMaxFittedColumnWidth));

    // Painting a labelled header is the header's own work; it must not throw
    // the sort and filter marks away.
    grid->columnHeader()->setSortedColumn(0, db::SortDirection::Descending);
    QVERIFY(grid->columnHeader()->marksFor(0).sorted);
    QVERIFY(!paint(*grid).isNull());

    // Another page clears the facts with the result; whoever sets them again
    // does not undo a width the user dragged.
    const int dragged = grid->columnWidth(0) + 41;
    grid->setColumnWidth(0, dragged);
    model->clear();
    model->beginResult(pageColumns());
    QVERIFY(model->columnFacts().isEmpty());
    deliver(*grid, *model);
    model->setColumnFacts({id, label});
    QCOMPARE(grid->columnWidth(0), dragged);
}

QTEST_MAIN(TestResultGrid)
#include "tst_resultgrid.moc"
