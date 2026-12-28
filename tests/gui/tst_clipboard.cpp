// SPDX-License-Identifier: GPL-3.0-or-later
#include <QApplication>
#include <QClipboard>
#include <QLineEdit>
#include <QMenu>
#include <QTest>
#include <QTimer>

#include <memory>

#include "support/TestSupport.h"
#include "ui/ClipboardCommands.h"
#include "ui/CommandPalette.h"
#include "ui/MainWindow.h"
#include "ui/QueryTab.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/SqlEditor.h"
#include "ui/TableTab.h"

using namespace bazashi;

namespace {
void fill(ui::ResultTableModel* model) {
    model->beginResult({db::ColumnMeta{.name = QStringLiteral("id")},
                        db::ColumnMeta{.name = QStringLiteral("name")}});
    auto chunk = std::make_shared<db::ResultChunk>(2);
    for (const QByteArray& value : {QByteArray("1"),
                                    QByteArray("one"),
                                    QByteArray("2"),
                                    QByteArray("two"),
                                    QByteArray("3")}) {
        chunk->appendValue(value.constData(), static_cast<int>(value.size()), false);
    }
    chunk->appendNull();
    model->appendChunk(chunk);
}

void selectRows(ui::ResultGrid* grid) {
    auto* selection = grid->selectionModel();
    selection->select(grid->model()->index(2, 0),
                      QItemSelectionModel::Select | QItemSelectionModel::Rows);
    selection->select(grid->model()->index(0, 0),
                      QItemSelectionModel::Select | QItemSelectionModel::Rows);
}
} // namespace

class TestClipboard : public QObject {
    Q_OBJECT
private slots:
    void aRegistryThatIsGoneIsNotCalled() {
        // What closing the window does, in the order it does it: the registry
        // first, then the focus moves. Only a sanitizer build notices.
        QWidget window;
        auto registry = std::make_unique<app::CommandRegistry>();
        ui::ClipboardCommands clipboard(*registry, &window);
        ui::SqlEditor editor(&window);
        clipboard.bind(&editor);
        window.show();
        window.activateWindow();
        editor.setFocus();
        QTRY_VERIFY(editor.hasFocus());
        registry.reset();
        editor.clearFocus();
        QVERIFY(!editor.hasFocus());
        editor.setFocus();
        QTest::keyClick(&editor, Qt::Key_C, Qt::ControlModifier);
    }

    void init() {
        QTest::failOnWarning(QRegularExpression(
            QStringLiteral("QObject::|Timers cannot be started|Ambiguous shortcut")));
        QApplication::clipboard()->setText(QStringLiteral("untouched"));
    }
    void copyRows_data() {
        QTest::addColumn<int>("modifier");
        QTest::newRow("ctrl") << static_cast<int>(Qt::ControlModifier);
        QTest::newRow("super") << static_cast<int>(Qt::MetaModifier);
    }
    void copyRows() {
        QFETCH(int, modifier);
        ui::MainWindow window;
        auto* tab = window.addQueryTab(nullptr);
        fill(tab->resultModel());
        window.show();
        window.activateWindow();
        auto* grid = tab->resultGrid();
        grid->setFocus();
        QTRY_VERIFY(grid->hasFocus());
        selectRows(grid);
        QTest::keyClick(grid, Qt::Key_C, Qt::KeyboardModifiers(modifier));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("1\tone\n3\t"));
        QVERIFY(window.commands().invoke(QStringLiteral("edit.copyWithHeaders")));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("id\tname\n1\tone\n3\t"));
        grid->clearSelection();
        QVERIFY(!window.commands().isEnabled(QStringLiteral("edit.copy")));
        QTest::keyClick(grid, Qt::Key_C, Qt::KeyboardModifiers(modifier));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("id\tname\n1\tone\n3\t"));
    }
    void queryCopyPaste_data() { copyRows_data(); }
    void queryCopyPaste() {
        QFETCH(int, modifier);
        ui::MainWindow window;
        auto* tab = window.addQueryTab(nullptr);
        auto* editor = tab->editor();
        const QString sql = QString::fromUtf8("SELECT 'ქართული';\n\tSELECT 2;\n");
        editor->setPlainText(sql);
        window.show();
        window.activateWindow();
        editor->setFocus();
        QTRY_VERIFY(editor->hasFocus());
        editor->selectAll();
        QTest::keyClick(editor, Qt::Key_C, Qt::KeyboardModifiers(modifier));
        QCOMPARE(QApplication::clipboard()->text(), sql);
        const QString replacement = QStringLiteral("SELECT 3;\nSELECT 4;");
        QApplication::clipboard()->setText(replacement);
        QTest::keyClick(editor, Qt::Key_V, Qt::KeyboardModifiers(modifier));
        QCOMPARE(editor->toPlainText(), replacement);
        editor->undo();
        QCOMPARE(editor->toPlainText(), sql);
        editor->setReadOnly(true);
        QVERIFY(!window.commands().invoke(QStringLiteral("edit.paste")));
        QTest::keyClick(editor, Qt::Key_V, Qt::KeyboardModifiers(modifier));
        QCOMPARE(editor->toPlainText(), sql);
    }
    void rightClickKeepsSelectionAndMenuCopiesIt() {
        ui::MainWindow window;
        auto* tab = window.addQueryTab(nullptr);
        fill(tab->resultModel());
        window.show();
        window.activateWindow();
        auto* grid = tab->resultGrid();
        grid->setFocus();
        QTRY_VERIFY(grid->hasFocus());
        selectRows(grid);
        const QPoint position = grid->visualRect(tab->resultModel()->index(0, 1)).center();
        QTest::mouseClick(grid->viewport(), Qt::RightButton, Qt::NoModifier, position);
        QCOMPARE(grid->selectionModel()->selectedIndexes().size(), 4);
        QCOMPARE(grid->currentIndex(), tab->resultModel()->index(0, 1));
        bool inspected = false;
        QTimer::singleShot(0, &window, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr) {
                return;
            }
            inspected = true;
            const auto actions = menu->actions();
            const QString title = actions.front()->text();
            actions.front()->trigger();
            menu->close();
            QVERIFY(title.startsWith(QStringLiteral("Copy 2 rows")));
            QVERIFY(title.contains(QStringLiteral("Ctrl+C")));
            QCOMPARE(menu->defaultAction(), actions.front());
        });
        emit grid->customContextMenuRequested(position);
        QVERIFY(inspected);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("1\tone\n3\t"));
        // An unselected row becomes the new selection, rather than copying old rows.
        QTest::mouseClick(grid->viewport(),
                          Qt::RightButton,
                          Qt::NoModifier,
                          grid->visualRect(tab->resultModel()->index(1, 1)).center());
        QCOMPARE(grid->selectionModel()->selectedIndexes(),
                 QModelIndexList{tab->resultModel()->index(1, 1)});
    }
    void browseMenuPutsSelectionBeforeCellActions() {
        QWidget window;
        app::CommandRegistry registry;
        ui::ClipboardCommands clipboard(registry, &window);
        ui::TableTab tab(nullptr, QStringLiteral("public"), QStringLiteral("items"), &window);
        auto* grid = tab.resultGrid();
        clipboard.bind(grid, QStringLiteral("\"public\".\"items\""));
        fill(tab.resultModel());
        window.resize(700, 500);
        tab.resize(700, 500);
        window.show();
        window.activateWindow();
        grid->setFocus();
        QTRY_VERIFY(grid->hasFocus());
        selectRows(grid);
        bool inspected = false;
        QTimer::singleShot(0, &window, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr) {
                return;
            }
            inspected = true;
            const auto actions = menu->actions();
            menu->close();
            QVERIFY(actions.front()->text().startsWith(QStringLiteral("Copy 2 rows")));
            QCOMPARE(actions.at(1)->text(), QStringLiteral("Copy with column headers"));
            QCOMPARE(actions.at(2)->text(), QStringLiteral("Copy as INSERT"));
            // Export is on the buttons, the shortcuts and the palette, not here.
            for (const QAction* action : actions) {
                QVERIFY2(!action->text().startsWith(QStringLiteral("Export")),
                         qPrintable(action->text()));
            }
            QVERIFY(!actions.back()->isSeparator());
            actions.front()->trigger();
        });
        emit grid->customContextMenuRequested(
            grid->visualRect(tab.resultModel()->index(0, 0)).center());
        QVERIFY(inspected);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("1\tone\n3\t"));
    }
    void cellLabelsAndInsertRespectTheSelection() {
        QWidget window;
        app::CommandRegistry registry;
        ui::ClipboardCommands clipboard(registry, &window);
        ui::ResultTableModel model;
        fill(&model);
        ui::ResultGrid grid(&window);
        grid.setModel(&model);
        clipboard.bind(&grid, QStringLiteral("\"public\".\"items\""));
        grid.selectionModel()->select(model.index(0, 1), QItemSelectionModel::Select);
        grid.selectionModel()->select(model.index(2, 1), QItemSelectionModel::Select);
        QMenu menu(&window);
        grid.addCopyActions(menu);
        QVERIFY(menu.actions().front()->text().startsWith(QStringLiteral("Copy 2 selected cells")));
        QVERIFY(registry.invoke(QStringLiteral("edit.copyAsInsert")));
        QCOMPARE(QApplication::clipboard()->text(),
                 QStringLiteral("SET standard_conforming_strings = on;\n"
                                "INSERT INTO \"public\".\"items\" (\"name\") VALUES ('one');\n"
                                "INSERT INTO \"public\".\"items\" (\"name\") VALUES (NULL);"));
        grid.selectionModel()->select(model.index(0, 0), QItemSelectionModel::Select);
        QVERIFY(!registry.invoke(QStringLiteral("edit.copyAsInsert")));
    }
    void paletteRetainsTheEditorTarget() {
        ui::MainWindow window;
        auto* tab = window.addQueryTab(nullptr, QStringLiteral("SELECT 1;"));
        window.show();
        window.activateWindow();
        tab->editor()->setFocus();
        QTRY_VERIFY(tab->editor()->hasFocus());
        tab->editor()->selectAll();
        window.showCommandPalette();
        auto* palette = window.commandPalette();
        palette->setFilter(QStringLiteral("Copy selection"));
        QCOMPARE(palette->currentCommandId(), QStringLiteral("edit.copy"));
        QVERIFY(palette->acceptCurrent());
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("SELECT 1;"));
    }
    void unrelatedTextFieldsKeepTheirClipboard() {
        ui::MainWindow window;
        auto* tab = window.addQueryTab(nullptr, QStringLiteral("SELECT 1;"));
        window.show();
        window.activateWindow();
        tab->editor()->setFocus();
        QTRY_VERIFY(tab->editor()->hasFocus());
        tab->editor()->selectAll();
        QLineEdit field(&window);
        field.setText(QStringLiteral("filter text"));
        field.show();
        field.setFocus();
        QTRY_VERIFY(field.hasFocus());
        QVERIFY(!window.commands().isEnabled(QStringLiteral("edit.copy")));
        field.selectAll();
        QTest::keyClick(&field, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("filter text"));
    }
};

int main(int argc, char** argv) {
    test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestClipboard testObject;
    return QTest::qExec(&testObject, argc, argv);
}
#include "tst_clipboard.moc"
