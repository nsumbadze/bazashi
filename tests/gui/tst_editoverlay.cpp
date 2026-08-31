// SPDX-License-Identifier: GPL-3.0-or-later
//
// The edit overlay on the result model.
//
// The chunks are immutable and shared by pointer across a thread boundary --
// the whole no-copy story rests on that -- so an edit is a value remembered
// beside the row, never a write into a chunk. These tests pin both halves:
// what the grid shows, and what gets sent.

#include <QAbstractItemModelTester>
#include <QApplication>
#include <QSignalSpy>
#include <QTest>

#include <memory>

#include "db/api/ResultChunk.h"
#include "support/TestSupport.h"
#include "ui/ResultTableModel.h"

using namespace bazashi;

namespace {

/// A two-column result: id (the key) and name.
db::ResultChunkPtr chunkOf(const QList<QPair<QString, QString>>& rows) {
    auto chunk = std::make_shared<db::ResultChunk>(2);
    for (const auto& row : rows) {
        const QByteArray id = row.first.toUtf8();
        chunk->appendValue(id.constData(), static_cast<int>(id.size()), false);
        if (row.second.isNull()) {
            chunk->appendNull();
        } else {
            const QByteArray name = row.second.toUtf8();
            chunk->appendValue(name.constData(), static_cast<int>(name.size()), false);
        }
    }
    return chunk;
}

QList<db::ColumnMeta> columns() {
    return {db::ColumnMeta{.name = QStringLiteral("id")},
            db::ColumnMeta{.name = QStringLiteral("name")}};
}

} // namespace

class TestEditOverlay : public QObject {
    Q_OBJECT

private slots:
    void init();

    void aModelWithoutAnIdentityIsNotEditable();
    void anEditIsShownInPlaceOfWhatWasRead();
    void theUnderlyingChunkIsNeverModified();
    void retypingTheSameValueIsNotAnEdit();
    void severalCellsInOneRowBecomeOneUpdate();
    void theIdentityComesFromTheValueAsRead();
    void aNewResultDiscardsPendingEdits();
    void theModelStillSatisfiesTheItemModelContractWhileDirty();

private:
    [[nodiscard]] static std::unique_ptr<ui::ResultTableModel> loaded();
};

void TestEditOverlay::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

std::unique_ptr<ui::ResultTableModel> TestEditOverlay::loaded() {
    auto model = std::make_unique<ui::ResultTableModel>();
    model->beginResult(columns());
    model->appendChunk(chunkOf({{QStringLiteral("1"), QStringLiteral("one")},
                                {QStringLiteral("2"), QStringLiteral("two")}}));
    model->endResult({});
    model->setEditable(true, {QStringLiteral("id")});
    return model;
}

void TestEditOverlay::aModelWithoutAnIdentityIsNotEditable() {
    // No primary key means no way to address a row, and an edit that cannot
    // name one row can change any number of them.
    auto model = loaded();
    model->setEditable(true, {});
    QVERIFY(!model->isEditable());
    QVERIFY(!model->flags(model->index(0, 1)).testFlag(Qt::ItemIsEditable));
    QVERIFY(!model->setData(model->index(0, 1), QStringLiteral("x"), Qt::EditRole));
    QCOMPARE(model->pendingCount(), 0);
}

void TestEditOverlay::anEditIsShownInPlaceOfWhatWasRead() {
    auto model = loaded();
    QSignalSpy changed(model.get(), &ui::ResultTableModel::pendingChangesChanged);

    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("edited"), Qt::EditRole));
    QCOMPARE(model->index(0, 1).data(Qt::DisplayRole).toString(), QStringLiteral("edited"));
    QVERIFY(model->index(0, 1).data(ui::ResultTableModel::kIsDirtyRole).toBool());
    QCOMPARE(model->pendingCount(), 1);
    QCOMPARE(changed.count(), 1);

    // Untouched cells are unaffected and not dirty.
    QCOMPARE(model->index(1, 1).data(Qt::DisplayRole).toString(), QStringLiteral("two"));
    QVERIFY(!model->index(1, 1).data(ui::ResultTableModel::kIsDirtyRole).toBool());
}

void TestEditOverlay::theUnderlyingChunkIsNeverModified() {
    // The chunk is shared by pointer and immutable by design. If an edit ever
    // reached it, every other holder of that pointer would see the change.
    auto model = loaded();
    const db::ResultChunk* chunk = model->chunkForRow(0);
    QVERIFY(chunk != nullptr);

    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("edited"), Qt::EditRole));

    QCOMPARE(model->chunkForRow(0), chunk);
    QCOMPARE(chunk->value(0, 1).text, QStringLiteral("one"));
}

void TestEditOverlay::retypingTheSameValueIsNotAnEdit() {
    // Clicking into a cell and pressing Enter would otherwise queue an update
    // that sets a row to what it already says.
    auto model = loaded();
    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("one"), Qt::EditRole));
    QCOMPARE(model->pendingCount(), 0);

    // And editing then reverting clears it rather than queueing a no-op.
    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("x"), Qt::EditRole));
    QCOMPARE(model->pendingCount(), 1);
    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("one"), Qt::EditRole));
    QCOMPARE(model->pendingCount(), 0);
}

void TestEditOverlay::severalCellsInOneRowBecomeOneUpdate() {
    auto model = loaded();
    QVERIFY(model->setData(model->index(0, 0), QStringLiteral("11"), Qt::EditRole));
    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("edited"), Qt::EditRole));
    QCOMPARE(model->pendingCount(), 2);

    const db::ChangeSet set =
        model->pendingChanges(QStringLiteral("app"), QStringLiteral("customer"));
    QCOMPARE(set.changes.size(), 1);
    QCOMPARE(set.changes.first().values.size(), 2);
}

void TestEditOverlay::theIdentityComesFromTheValueAsRead() {
    // Editing a key column must still address the row it was read from. Taking
    // the identity from the overlay would send the update looking for the row
    // it is about to create.
    auto model = loaded();
    QVERIFY(model->setData(model->index(0, 0), QStringLiteral("999"), Qt::EditRole));

    const db::ChangeSet set =
        model->pendingChanges(QStringLiteral("app"), QStringLiteral("customer"));
    QCOMPARE(set.changes.size(), 1);
    QCOMPARE(set.changes.first().identity.size(), 1);
    QCOMPARE(set.changes.first().identity.first().column, QStringLiteral("id"));
    QCOMPARE(set.changes.first().identity.first().value.value(), QStringLiteral("1"));
    QCOMPARE(set.changes.first().values.first().value.value(), QStringLiteral("999"));
}

void TestEditOverlay::aNewResultDiscardsPendingEdits() {
    // An overlay pointing at rows that have been replaced points at whatever
    // ends up in those positions next.
    auto model = loaded();
    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("edited"), Qt::EditRole));
    QCOMPARE(model->pendingCount(), 1);

    model->beginResult(columns());
    QCOMPARE(model->pendingCount(), 0);
}

void TestEditOverlay::theModelStillSatisfiesTheItemModelContractWhileDirty() {
    auto model = loaded();
    QAbstractItemModelTester tester(model.get(),
                                    QAbstractItemModelTester::FailureReportingMode::Fatal);
    QVERIFY(model->setData(model->index(0, 1), QStringLiteral("edited"), Qt::EditRole));
    model->discardEdits();
    QCOMPARE(model->pendingCount(), 0);
    QCOMPARE(model->index(0, 1).data(Qt::DisplayRole).toString(), QStringLiteral("one"));
}

int main(int argc, char** argv) {
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestEditOverlay testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_editoverlay.moc"
