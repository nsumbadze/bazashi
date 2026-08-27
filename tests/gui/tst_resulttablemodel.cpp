// SPDX-License-Identifier: GPL-3.0-or-later
//
// The GUI-thread half of the streaming design: chunks arrive as immutable
// shared pointers and are accumulated behind proper insert notifications.

#include <QAbstractItemModelTester>
#include <QApplication>
#include <QSignalSpy>
#include <QTableView>
#include <QTest>

#include "db/api/ResultChunk.h"
#include "support/TestSupport.h"
#include "ui/ResultTableModel.h"

using namespace bazashi;
using bazashi::ui::ResultTableModel;

namespace {

QList<db::ColumnMeta> twoColumns() {
    db::ColumnMeta id;
    id.name = QStringLiteral("id");
    db::ColumnMeta label;
    label.name = QStringLiteral("label");
    return {id, label};
}

db::ResultChunkPtr makeChunk(int firstId, int rows) {
    auto chunk = std::make_shared<db::ResultChunk>(2);
    chunk->reserve(rows, 64 * static_cast<std::size_t>(rows));
    for (int i = 0; i < rows; ++i) {
        const QByteArray id = QByteArray::number(firstId + i);
        const QByteArray label = "label-" + id;
        chunk->appendValue(id.constData(), static_cast<int>(id.size()), false);
        chunk->appendValue(label.constData(), static_cast<int>(label.size()), false);
    }
    return chunk;
}

} // namespace

class TestResultTableModel : public QObject {
    Q_OBJECT

private slots:
    void satisfiesTheModelContract();
    void emptyResultStillHasItsColumns();
    void rowsSpanChunkBoundariesInOrder();
    void insertNotificationsMatchTheRowsAdded();
    void chunksAreReferencedNotCopied();
    void nullRendersDistinguishablyFromTheStringNull();
    void invalidEncodingIsSurfacedInTheTooltip();
    void aTableViewMaterializesNoWidgetsPerCell();
};

void TestResultTableModel::satisfiesTheModelContract() {
    // QAbstractItemModelTester catches the index/parent/notification mistakes
    // that otherwise show up as a corrupted view three features later.
    ResultTableModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);

    model.beginResult(twoColumns());
    model.appendChunk(makeChunk(1, 10));
    model.appendChunk(makeChunk(11, 10));
    model.endResult({});

    QCOMPARE(model.rowCount(), 20);
    QCOMPARE(model.columnCount(), 2);
}

void TestResultTableModel::emptyResultStillHasItsColumns() {
    // Column metadata arrives as its own event precisely so that this works.
    ResultTableModel model;
    model.beginResult(twoColumns());
    model.endResult({});

    QCOMPARE(model.rowCount(), 0);
    QCOMPARE(model.columnCount(), 2);
    QCOMPARE(model.headerData(1, Qt::Horizontal, Qt::DisplayRole).toString(),
             QStringLiteral("label"));
}

void TestResultTableModel::rowsSpanChunkBoundariesInOrder() {
    ResultTableModel model;
    model.beginResult(twoColumns());
    model.appendChunk(makeChunk(1, 3));
    model.appendChunk(makeChunk(4, 5));
    model.appendChunk(makeChunk(9, 2));

    QCOMPARE(model.rowCount(), 10);
    for (int row = 0; row < 10; ++row) {
        QCOMPARE(model.index(row, 0).data().toString(), QString::number(row + 1));
        QCOMPARE(model.index(row, 1).data().toString(), QStringLiteral("label-%1").arg(row + 1));
    }
}

void TestResultTableModel::insertNotificationsMatchTheRowsAdded() {
    // A view that is told the wrong range paints stale cells. This is the
    // failure mode QAbstractItemModelTester cannot always see.
    ResultTableModel model;
    model.beginResult(twoColumns());

    QSignalSpy aboutToInsert(&model, &QAbstractItemModel::rowsAboutToBeInserted);
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);

    model.appendChunk(makeChunk(1, 4));
    model.appendChunk(makeChunk(5, 6));

    QCOMPARE(inserted.count(), 2);
    QCOMPARE(aboutToInsert.count(), 2);
    QCOMPARE(inserted.at(0).at(1).toInt(), 0);
    QCOMPARE(inserted.at(0).at(2).toInt(), 3);
    QCOMPARE(inserted.at(1).at(1).toInt(), 4);
    QCOMPARE(inserted.at(1).at(2).toInt(), 9);
}

void TestResultTableModel::chunksAreReferencedNotCopied() {
    // The structural check behind the "zero payload copies" budget: the address
    // the model serves a row from is the address of the chunk that was handed in.
    ResultTableModel model;
    model.beginResult(twoColumns());

    const db::ResultChunkPtr chunk = makeChunk(1, 5);
    const db::ResultChunk* address = chunk.get();
    model.appendChunk(chunk);

    QCOMPARE(model.chunkForRow(0), address);
    QCOMPARE(model.chunkForRow(4), address);
}

void TestResultTableModel::nullRendersDistinguishablyFromTheStringNull() {
    // In a database client this distinction matters more than almost anywhere
    // else: "why is this empty" has two different answers.
    auto chunk = std::make_shared<db::ResultChunk>(2);
    chunk->appendNull();
    chunk->appendValue("NULL", 4, false);

    ResultTableModel model;
    model.beginResult(twoColumns());
    model.appendChunk(chunk);

    const QModelIndex sqlNull = model.index(0, 0);
    const QModelIndex literalText = model.index(0, 1);

    QCOMPARE(sqlNull.data(Qt::DisplayRole).toString(), QStringLiteral("NULL"));
    QCOMPARE(literalText.data(Qt::DisplayRole).toString(), QStringLiteral("NULL"));

    // Same text, so the difference has to be carried by role and styling.
    QVERIFY(sqlNull.data(ResultTableModel::kIsNullRole).toBool());
    QVERIFY(!literalText.data(ResultTableModel::kIsNullRole).toBool());
    QVERIFY(sqlNull.data(Qt::FontRole).value<QFont>().italic());
    QVERIFY(!literalText.data(Qt::FontRole).isValid());
    QVERIFY(sqlNull.data(Qt::ToolTipRole).toString().contains(QStringLiteral("SQL NULL")));

    // And editing a NULL must not hand back the four characters "NULL".
    QVERIFY(sqlNull.data(Qt::EditRole).toString().isEmpty());
}

void TestResultTableModel::invalidEncodingIsSurfacedInTheTooltip() {
    auto chunk = std::make_shared<db::ResultChunk>(2);
    const char invalid[] = "\xff\xfe";
    chunk->appendValue(invalid, 2, false);
    chunk->appendValue("fine", 4, false);

    ResultTableModel model;
    model.beginResult(twoColumns());
    model.appendChunk(chunk);

    QVERIFY(model.index(0, 0).data(ResultTableModel::kInvalidEncodingRole).toBool());
    QVERIFY(model.index(0, 0)
                .data(Qt::ToolTipRole)
                .toString()
                .contains(QStringLiteral("not valid UTF-8")));
    QVERIFY(!model.index(0, 1).data(ResultTableModel::kInvalidEncodingRole).toBool());
}

void TestResultTableModel::aTableViewMaterializesNoWidgetsPerCell() {
    // The budget that makes large results viable at all. QTableView over an
    // abstract model creates no widget per cell; setIndexWidget would, and this
    // is the guard against someone reaching for it later.
    ResultTableModel model;
    model.beginResult(twoColumns());
    for (int i = 0; i < 25; ++i) {
        model.appendChunk(makeChunk(1 + i * 200, 200));
    }
    QCOMPARE(model.rowCount(), 5000);

    const int widgetsBefore = QApplication::allWidgets().size();

    QTableView view;
    view.setModel(&model);
    view.resize(800, 600);
    view.show();
    QTest::qWait(50);

    const int widgetsAfter = QApplication::allWidgets().size();
    const int created = widgetsAfter - widgetsBefore;

    // A table view brings its own scrollbars, viewport and headers -- a handful
    // of widgets. Anything near the row count would mean per-cell widgets.
    QVERIFY2(
        created < 50,
        qPrintable(QStringLiteral("%1 widgets for %2 rows").arg(created).arg(model.rowCount())));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestResultTableModel testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_resulttablemodel.moc"
