// SPDX-License-Identifier: GPL-3.0-or-later
//
// The panel a column header opens, and the marks the header carries.
//
// Neither needs a database: the menu is told what the column already has on it
// and reports what the user asked for, and the header is told which sections
// are sorted and filtered. Everything that needs a server is in tst_browse.
//
// The header assertions are pixel counts rather than screenshots, for the
// reason the delegate's are: what matters is that the mark is visibly there,
// not the exact shade of it.

#include <QApplication>
#include <QComboBox>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>

#include "support/TestSupport.h"
#include "ui/ColumnMenu.h"
#include "ui/GridHeader.h"
#include "ui/Theme.h"

using namespace bazashi;
using namespace bazashi::ui;

namespace {

ColumnMenu::State textColumn() {
    ColumnMenu::State state;
    state.column = QStringLiteral("migration");
    state.kind = db::ColumnKind::Text;
    return state;
}

/// The label on a sort row, without the arrow glued to the front of it.
QString words(const QPushButton* row) {
    return row->text().section(QStringLiteral("   "), -1).trimmed();
}

QPushButton* sortRow(const ColumnMenu& menu, int index) {
    const QList<QPushButton*> rows = menu.findChildren<QPushButton*>(
        QStringLiteral("columnMenuRow"), Qt::FindDirectChildrenOnly);
    return index < rows.size() ? rows.at(index) : nullptr;
}

/// Pixels of the accent in a painted header section: the arrow, the funnel, or
/// both. The chevron is the muted colour, so it never counts here.
int accentPixels(const QImage& image) {
    const QRgb accent = ThemeManager::shared().palette().accent.rgb() | 0xFF000000U;
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if ((image.pixel(x, y) | 0xFF000000U) == accent) {
                ++count;
            }
        }
    }
    return count;
}

} // namespace

class TestColumnMenu : public QObject {
    Q_OBJECT

private slots:
    void init();

    void itOpensShowingWhatTheColumnAlreadyHas();
    void typingAValueAsksForAFilterOnThatColumn();
    void emptyingTheBoxClearsTheFilterRatherThanMatchingNothing();
    void anOperatorThatTakesNoValueDisablesTheBox();
    void theTwoDirectionsAreNamedAfterWhatTheColumnHolds();
    void eachDirectionIsAskedForByName();
    void aSortedSectionIsMarkedAndAnUnsortedOneIsNot();
    void aFilteredSectionIsMarkedAsWell();
    void theHeaderLeavesRoomForItsMarks();
};

void TestColumnMenu::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestColumnMenu::itOpensShowingWhatTheColumnAlreadyHas() {
    // A blank form over a filtered column is the panel telling the user the
    // filter is gone when it is still on.
    ColumnMenu menu;
    ColumnMenu::State state = textColumn();
    state.hasFilter = true;
    state.filter = db::ColumnFilter{.column = QStringLiteral("migration"),
                                    .op = db::FilterOperator::StartsWith,
                                    .value = QStringLiteral("2026_08")};
    state.hasSort = true;
    state.sort = db::SortDirection::Descending;

    menu.popUp(state, QPoint(100, 100));

    QCOMPARE(menu.valueField()->text(), QStringLiteral("2026_08"));
    QCOMPARE(menu.operatorField()->currentData().toInt(),
             static_cast<int>(db::FilterOperator::StartsWith));
    QVERIFY(sortRow(menu, 1) != nullptr);
    QVERIFY2(sortRow(menu, 1)->isChecked(), "descending was on, so descending is the marked row");
    QVERIFY(!sortRow(menu, 0)->isChecked());
    menu.close();
}

void TestColumnMenu::typingAValueAsksForAFilterOnThatColumn() {
    ColumnMenu menu;
    QSignalSpy asked(&menu, &ColumnMenu::filterRequested);

    menu.popUp(textColumn(), QPoint(100, 100));
    menu.valueField()->setText(QStringLiteral("audit_"));
    QTest::keyClick(menu.valueField(), Qt::Key_Return);

    QCOMPARE(asked.size(), 1);
    const auto filter = asked.first().first().value<db::ColumnFilter>();
    QCOMPARE(filter.column, QStringLiteral("migration"));
    QCOMPARE(filter.value, QStringLiteral("audit_"));
    // Containment, not equality: a column header promises "type what you are
    // looking for", and equality over a text column matches almost nothing.
    QCOMPARE(filter.op, db::FilterOperator::Contains);
}

void TestColumnMenu::emptyingTheBoxClearsTheFilterRatherThanMatchingNothing() {
    // Deleting the text and pressing Return is what people try first, and
    // "filter this column to the empty string" is never what they meant.
    ColumnMenu menu;
    QSignalSpy cleared(&menu, &ColumnMenu::filterCleared);
    QSignalSpy asked(&menu, &ColumnMenu::filterRequested);

    ColumnMenu::State state = textColumn();
    state.hasFilter = true;
    state.filter = db::ColumnFilter{.column = QStringLiteral("migration"),
                                    .op = db::FilterOperator::Contains,
                                    .value = QStringLiteral("audit_")};
    menu.popUp(state, QPoint(100, 100));

    menu.valueField()->clear();
    QTest::keyClick(menu.valueField(), Qt::Key_Return);

    QCOMPARE(asked.size(), 0);
    QCOMPARE(cleared.size(), 1);
    QCOMPARE(cleared.first().first().toString(), QStringLiteral("migration"));
}

void TestColumnMenu::anOperatorThatTakesNoValueDisablesTheBox() {
    ColumnMenu menu;
    QSignalSpy asked(&menu, &ColumnMenu::filterRequested);
    menu.popUp(textColumn(), QPoint(100, 100));

    menu.operatorField()->setCurrentIndex(
        menu.operatorField()->findData(static_cast<int>(db::FilterOperator::IsNull)));
    QVERIFY2(!menu.valueField()->isEnabled(), "a box that is ignored should say so");

    // And IS NULL still applies, although the box it left disabled is empty:
    // treating that as "no value, so no filter" would make the operator
    // unusable from here.
    QTest::keyClick(menu.valueField(), Qt::Key_Return);
    QCOMPARE(asked.size(), 1);
    QCOMPARE(asked.first().first().value<db::ColumnFilter>().op, db::FilterOperator::IsNull);
}

void TestColumnMenu::theTwoDirectionsAreNamedAfterWhatTheColumnHolds() {
    ColumnMenu menu;

    ColumnMenu::State state = textColumn();
    menu.popUp(state, QPoint(100, 100));
    const QString textUp = words(sortRow(menu, 0));
    menu.close();

    state.kind = db::ColumnKind::Number;
    menu.popUp(state, QPoint(100, 100));
    const QString numberUp = words(sortRow(menu, 0));
    menu.close();

    state.kind = db::ColumnKind::Temporal;
    menu.popUp(state, QPoint(100, 100));
    const QString dateUp = words(sortRow(menu, 0));
    menu.close();

    // The server orders by the column's own type either way. These are the
    // words for it, and three different types described with one sentence is
    // the menu declining to say what the click does.
    QVERIFY2(textUp != numberUp, qPrintable(textUp + QStringLiteral(" / ") + numberUp));
    QVERIFY2(numberUp != dateUp, qPrintable(numberUp + QStringLiteral(" / ") + dateUp));
    QVERIFY(!textUp.isEmpty());
}

void TestColumnMenu::eachDirectionIsAskedForByName() {
    // The point of the menu over clicking the header: you say which way round
    // you want it, instead of clicking until it happens to be that way.
    ColumnMenu menu;
    QSignalSpy sorted(&menu, &ColumnMenu::sortRequested);
    QSignalSpy unsorted(&menu, &ColumnMenu::sortCleared);

    menu.popUp(textColumn(), QPoint(100, 100));
    sortRow(menu, 1)->click();
    QCOMPARE(sorted.size(), 1);
    QCOMPARE(sorted.first().at(0).toString(), QStringLiteral("migration"));
    QCOMPARE(sorted.first().at(1).value<db::SortDirection>(), db::SortDirection::Descending);

    menu.popUp(textColumn(), QPoint(100, 100));
    sortRow(menu, 0)->click();
    QCOMPARE(sorted.size(), 2);
    QCOMPARE(sorted.at(1).at(1).value<db::SortDirection>(), db::SortDirection::Ascending);

    menu.popUp(textColumn(), QPoint(100, 100));
    sortRow(menu, 2)->click();
    QCOMPARE(unsorted.size(), 1);
}

void TestColumnMenu::aSortedSectionIsMarkedAndAnUnsortedOneIsNot() {
    QStandardItemModel model(1, 2);
    model.setHorizontalHeaderLabels({QStringLiteral("id"), QStringLiteral("migration")});

    GridHeader header;
    header.setModel(&model);
    header.resize(400, 24);

    const auto paint = [&header] {
        QImage image(200, 24, QImage::Format_ARGB32);
        image.fill(ThemeManager::shared().palette().background);
        QPainter painter(&image);
        header.render(&painter, QPoint(0, 0), QRegion(0, 0, 200, 24));
        painter.end();
        return image;
    };

    const int plain = accentPixels(paint());
    header.setSortedColumn(0, db::SortDirection::Descending);
    const int marked = accentPixels(paint());

    QVERIFY2(marked > plain,
             qPrintable(
                 QStringLiteral("accent pixels %1 did not rise above %2").arg(marked).arg(plain)));

    header.setSortedColumn(-1, db::SortDirection::Ascending);
    QCOMPARE(accentPixels(paint()), plain);
}

void TestColumnMenu::aFilteredSectionIsMarkedAsWell() {
    // A filtered column that looks like every other column is how a user comes
    // to believe a table has eight rows in it.
    QStandardItemModel model(1, 2);
    model.setHorizontalHeaderLabels({QStringLiteral("id"), QStringLiteral("migration")});

    GridHeader header;
    header.setModel(&model);
    header.resize(400, 24);

    const auto paint = [&header] {
        QImage image(200, 24, QImage::Format_ARGB32);
        image.fill(ThemeManager::shared().palette().background);
        QPainter painter(&image);
        header.render(&painter, QPoint(0, 0), QRegion(0, 0, 200, 24));
        painter.end();
        return image;
    };

    const int plain = accentPixels(paint());
    header.setFilteredColumns({0});
    QVERIFY(accentPixels(paint()) > plain);

    header.setFilteredColumns({});
    QCOMPARE(accentPixels(paint()), plain);
}

void TestColumnMenu::theHeaderLeavesRoomForItsMarks() {
    // Reserved in the size rather than painted over the text: a column sized
    // to its contents has no spare pixels, so the arrow would land on the last
    // letter of the column's name.
    QStandardItemModel model(1, 1);
    model.setHorizontalHeaderLabels({QStringLiteral("migration")});

    GridHeader mine;
    mine.setModel(&model);
    QHeaderView plain(Qt::Horizontal);
    plain.setModel(&model);

    QVERIFY2(mine.sectionSizeHint(0) > plain.sectionSizeHint(0),
             "the section has to be wider than the text alone");
}

QTEST_MAIN(TestColumnMenu)
#include "tst_columnmenu.moc"
