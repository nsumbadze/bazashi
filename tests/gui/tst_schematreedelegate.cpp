// SPDX-License-Identifier: GPL-3.0-or-later
//
// How a sidebar row is painted.
//
// The stylesheet blanks QTreeView's own item background so that a selected row
// is never a system-blue block on a green theme. That makes this delegate the
// only thing drawing selection -- so a row it declines to paint gets no
// selection at all, which is exactly what happened to connection rows: they
// carry an icon rather than a glyph, took the base-class path, and came out
// looking identical whether selected or not.
//
// These tests are pixel counts rather than screenshots. What matters is that
// something visibly changes, not the exact shade it changes to.

#include <QApplication>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QStandardItemModel>
#include <QStyleOptionViewItem>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/SchemaTreeDelegate.h"
#include "ui/SchemaTreeModel.h"
#include "ui/Theme.h"

using namespace bazashi::ui;

namespace {

constexpr int kWidth = 200;
constexpr int kHeight = 22;

/// Pixels in the left edge that are exactly the accent: the selection bar.
int accentBarPixels(const QImage& image) {
    const QRgb accent = ThemeManager::shared().palette().accent.rgb();
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < 3; ++x) {
            if ((image.pixel(x, y) | 0xFF000000U) == (accent | 0xFF000000U)) {
                ++count;
            }
        }
    }
    return count;
}

/// Pixels anywhere in the row that are not the plain background. A wash over
/// the whole row moves thousands of them; text alone moves a few dozen.
int pixelsDifferingFromBackground(const QImage& image) {
    const QRgb background = ThemeManager::shared().palette().background.rgb() | 0xFF000000U;
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if ((image.pixel(x, y) | 0xFF000000U) != background) {
                ++count;
            }
        }
    }
    return count;
}

/// One row, painted. `decorate` gives it a connection-style icon instead of a
/// glyph, which is the case the delegate used to skip.
QImage render(QStyle::State state, bool decorate, bool withGlyph) {
    QStandardItemModel model;
    auto* item = new QStandardItem(QStringLiteral("local postgres"));
    if (withGlyph) {
        item->setData(QStringLiteral("#"), SchemaTreeModel::kGlyphRole);
        item->setData(QStringLiteral("table"), SchemaTreeModel::kDetailRole);
    }
    if (decorate) {
        QPixmap pixmap(12, 12);
        pixmap.fill(ThemeManager::shared().palette().success);
        item->setIcon(QIcon(pixmap));
    }
    model.appendRow(item);

    QImage image(kWidth, kHeight, QImage::Format_ARGB32);
    image.fill(ThemeManager::shared().palette().background);

    QStyleOptionViewItem option;
    option.rect = QRect(0, 0, kWidth, kHeight);
    option.state = state;
    option.decorationSize = QSize(14, 14);
    option.font = QApplication::font();

    QPainter painter(&image);
    SchemaTreeDelegate delegate;
    delegate.paint(&painter, option, model.index(0, 0));
    painter.end();
    return image;
}

} // namespace

class TestSchemaTreeDelegate : public QObject {
    Q_OBJECT

private slots:
    void init();

    void anUnselectedRowIsPlain();
    void aSelectedRowGetsTheAccentBarAndAWash();
    void aConnectionRowIsSelectedJustAsVisibly();
    void selectionIsClearlyStrongerThanHover();
};

void TestSchemaTreeDelegate::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestSchemaTreeDelegate::anUnselectedRowIsPlain() {
    // The control. Without it, a delegate that painted the accent over
    // everything unconditionally would pass every other test here.
    const QImage image = render(QStyle::State_Enabled, false, true);
    QCOMPARE(accentBarPixels(image), 0);
    QVERIFY2(pixelsDifferingFromBackground(image) < kWidth * kHeight / 4,
             "an unselected row should be text on the background, not a wash");
}

void TestSchemaTreeDelegate::aSelectedRowGetsTheAccentBarAndAWash() {
    const QImage image = render(QStyle::State_Enabled | QStyle::State_Selected, false, true);
    QCOMPARE(accentBarPixels(image), 3 * kHeight);
    QVERIFY2(pixelsDifferingFromBackground(image) > kWidth * kHeight / 2,
             "a selected row should be washed across its width");
}

void TestSchemaTreeDelegate::aConnectionRowIsSelectedJustAsVisibly() {
    // The regression. A connection row has an icon and neither a glyph nor a
    // detail, and while the delegate returned early for exactly that shape it
    // was the one row in the tree with no selection at all -- which is the row
    // users select most, because every connection command acts on it.
    const QImage image =
        render(QStyle::State_Enabled | QStyle::State_Selected, /*decorate=*/true, false);
    QCOMPARE(accentBarPixels(image), 3 * kHeight);
    QVERIFY(pixelsDifferingFromBackground(image) > kWidth * kHeight / 2);
}

void TestSchemaTreeDelegate::selectionIsClearlyStrongerThanHover() {
    // They appear together constantly: the row under the pointer is usually
    // the row that was just clicked. A selection only slightly stronger than
    // the hover reads as no selection at all.
    const QImage hovered = render(QStyle::State_Enabled | QStyle::State_MouseOver, true, false);
    const QImage selected = render(QStyle::State_Enabled | QStyle::State_Selected, true, false);

    QCOMPARE(accentBarPixels(hovered), 0);
    QCOMPARE(accentBarPixels(selected), 3 * kHeight);

    // Both wash the row, so the count of moved pixels cannot separate them.
    // The strength of the wash can: sample a point past the text.
    const QPoint sample(kWidth - 8, kHeight / 2);
    const QColor background = ThemeManager::shared().palette().background;
    const auto distance = [&background](const QColor& colour) {
        return qAbs(colour.red() - background.red()) + qAbs(colour.green() - background.green()) +
               qAbs(colour.blue() - background.blue());
    };

    const int hoverDistance = distance(hovered.pixelColor(sample));
    const int selectedDistance = distance(selected.pixelColor(sample));
    QVERIFY2(selectedDistance > hoverDistance * 2,
             qPrintable(QStringLiteral("hover moved %1, selection moved %2")
                            .arg(hoverDistance)
                            .arg(selectedDistance)));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestSchemaTreeDelegate testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_schematreedelegate.moc"
