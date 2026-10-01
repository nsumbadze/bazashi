// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ClipboardCommands.h"

#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QMenu>
#include <QSet>

#include "app/CommandRegistry.h"
#include "ui/CommandPalette.h"
#include "ui/ExportRunner.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/SqlEditor.h"

namespace bazashi::ui {

ClipboardCommands::ClipboardCommands(app::CommandRegistry& registry, QWidget* window)
    : QObject(window),
      m_registry(registry),
      m_window(window) {
    using app::Command;
    using app::CommandCategory;
    m_registry.add(
        Command{.id = QStringLiteral("edit.copy"),
                .title = tr("Copy selection"),
                .category = CommandCategory::Query,
                .defaultShortcut = QStringLiteral("Ctrl+C"),
                .alternateShortcuts = {QStringLiteral("Meta+C"), QStringLiteral("Ctrl+Insert")},
                .isEnabled =
                    [this] {
                        const auto* editor = qobject_cast<SqlEditor*>(m_target.data());
                        return editor != nullptr ? editor->textCursor().hasSelection()
                                                 : selectedGrid() != nullptr;
                    },
                .invoke =
                    [this] {
                        if (auto* editor = qobject_cast<SqlEditor*>(m_target.data())) {
                            editor->copy();
                        } else {
                            copyGrid(false, false);
                        }
                    }});
    m_registry.add(
        Command{.id = QStringLiteral("edit.paste"),
                .title = tr("Paste into query"),
                .category = CommandCategory::Query,
                .defaultShortcut = QStringLiteral("Ctrl+V"),
                .alternateShortcuts = {QStringLiteral("Meta+V"), QStringLiteral("Shift+Insert")},
                .isEnabled =
                    [this] {
                        const auto* editor = qobject_cast<SqlEditor*>(m_target.data());
                        return editor != nullptr && !editor->isReadOnly() && editor->canPaste();
                    },
                .invoke = [this] { qobject_cast<SqlEditor*>(m_target.data())->paste(); }});
    m_registry.add(Command{.id = QStringLiteral("edit.copyWithHeaders"),
                           .title = tr("Copy with column headers"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled = [this] { return selectedGrid() != nullptr; },
                           .invoke = [this] { copyGrid(true, false); }});
    m_registry.add(Command{.id = QStringLiteral("edit.copyAsInsert"),
                           .title = tr("Copy as INSERT"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const ResultGrid* grid = selectedGrid();
                                   if (grid == nullptr || grid->qualifiedTable().isEmpty()) {
                                       return false;
                                   }
                                   // INSERT needs the same columns in every row. A sparse selection
                                   // cannot be represented by inventing values for the missing
                                   // cells.
                                   QSet<int> rows;
                                   QSet<int> columns;
                                   const auto selected = grid->selectionModel()->selectedIndexes();
                                   for (const auto& index : selected) {
                                       rows.insert(index.row());
                                       columns.insert(index.column());
                                   }
                                   return selected.size() == rows.size() * columns.size();
                               },
                           .invoke = [this] { copyGrid(false, true); }});
    m_registry.add(Command{.id = QStringLiteral("edit.copyValue"),
                           .title = tr("Copy current cell"),
                           .category = CommandCategory::Query,
                           .defaultShortcut = {},
                           .alternateShortcuts = {},
                           .isEnabled =
                               [this] {
                                   const auto* grid = qobject_cast<ResultGrid*>(m_target.data());
                                   return grid != nullptr && grid->currentIndex().isValid();
                               },
                           .invoke =
                               [this] {
                                   const auto index =
                                       qobject_cast<ResultGrid*>(m_target.data())->currentIndex();
                                   QApplication::clipboard()->setText(
                                       index.data(ResultTableModel::kIsNullRole).toBool()
                                           ? QString()
                                           : index.data().toString());
                               }});

    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        // Popups temporarily take focus, but act on the selection that opened them.
        if (now != nullptr && m_window->isAncestorOf(now) &&
            (qobject_cast<QMenu*>(now->window()) != nullptr ||
             qobject_cast<CommandPalette*>(now->window()) != nullptr)) {
            return;
        }
        if (now != nullptr && m_window->isAncestorOf(now) &&
            (qobject_cast<SqlEditor*>(now) != nullptr ||
             qobject_cast<ResultGrid*>(now) != nullptr)) {
            setTarget(now);
        } else if (QApplication::activePopupWidget() == nullptr) {
            setTarget(nullptr);
        }
    });
    connect(QApplication::clipboard(),
            &QClipboard::dataChanged,
            &m_registry,
            &app::CommandRegistry::contextChanged);
}

void ClipboardCommands::setTarget(QWidget* target) {
    m_target = target;
    m_registry.contextChanged();
}

void ClipboardCommands::bind(SqlEditor* editor) {
    editor->installEventFilter(this);
    connect(
        editor, &SqlEditor::selectionChanged, &m_registry, &app::CommandRegistry::contextChanged);
    connect(editor, &SqlEditor::textChanged, &m_registry, &app::CommandRegistry::contextChanged);
}

void ClipboardCommands::bind(ResultGrid* grid, const QString& qualifiedTable) {
    grid->setClipboardCommands(this, qualifiedTable);
    grid->installEventFilter(this);
    connect(grid->selectionModel(),
            &QItemSelectionModel::selectionChanged,
            &m_registry,
            &app::CommandRegistry::contextChanged);
    connect(grid->selectionModel(),
            &QItemSelectionModel::currentChanged,
            &m_registry,
            &app::CommandRegistry::contextChanged);
}

bool ClipboardCommands::eventFilter(QObject* watched, QEvent* event) {
    if (QApplication::focusWidget() != watched ||
        (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress)) {
        return QObject::eventFilter(watched, event);
    }
    const auto* key = static_cast<QKeyEvent*>(event);
    const bool copy = key->matches(QKeySequence::Copy) ||
                      (key->key() == Qt::Key_C && key->modifiers() == Qt::MetaModifier);
    const bool paste = key->matches(QKeySequence::Paste) ||
                       (key->key() == Qt::Key_V && key->modifiers() == Qt::MetaModifier);
    if (!copy && (!paste || qobject_cast<SqlEditor*>(watched) == nullptr)) {
        return QObject::eventFilter(watched, event);
    }
    // Let the registry be the gate even for QTextEdit's built-in shortcuts.
    // No forwarded key events: an ignored event can propagate back recursively.
    event->accept();
    if (event->type() == QEvent::KeyPress) {
        setTarget(qobject_cast<QWidget*>(watched));
        static_cast<void>(
            m_registry.invoke(copy ? QStringLiteral("edit.copy") : QStringLiteral("edit.paste")));
    }
    return true;
}

ResultGrid* ClipboardCommands::selectedGrid() const {
    auto* grid = qobject_cast<ResultGrid*>(m_target.data());
    return grid != nullptr && grid->selectionModel() != nullptr &&
                   grid->selectionModel()->hasSelection() &&
                   qobject_cast<ResultTableModel*>(grid->model()) != nullptr
               ? grid
               : nullptr;
}

void ClipboardCommands::copyGrid(bool headers, bool insert) {
    const ResultGrid* grid = selectedGrid();
    if (grid == nullptr) {
        return;
    }
    QApplication::clipboard()->setText(
        copySelection(*qobject_cast<ResultTableModel*>(grid->model()),
                      grid->selectionModel()->selectedIndexes(),
                      insert ? grid->qualifiedTable() : QString(),
                      headers));
}

QAction* ClipboardCommands::addMenuAction(QMenu& menu, const QString& id, const QString& title) {
    const auto* command = m_registry.find(id);
    QAction* action = menu.addAction(title.isEmpty() ? command->title : title);
    action->setEnabled(m_registry.isEnabled(id));
    // Display the shortcut without registering a competing shortcut on the popup.
    if (!command->defaultShortcut.isEmpty()) {
        action->setText(action->text() + QLatin1Char('\t') +
                        QKeySequence(command->defaultShortcut).toString(QKeySequence::NativeText));
    }
    connect(action, &QAction::triggered, this, [this, id] {
        static_cast<void>(m_registry.invoke(id));
    });
    return action;
}

void ClipboardCommands::addCopyActions(QMenu& menu, ResultGrid* grid) {
    setTarget(grid);
    const auto selected = grid->selectionModel()->selectedIndexes();
    QString title = tr("Copy selection");
    if (selected.size() == 1) {
        title = tr("Copy value");
    } else if (!selected.isEmpty()) {
        const auto rows = grid->selectionModel()->selectedRows();
        if (rows.size() * grid->model()->columnCount() == selected.size()) {
            title = rows.size() == 1 ? tr("Copy row") : tr("Copy %1 rows").arg(rows.size());
        } else {
            title = tr("Copy %1 selected cells").arg(selected.size());
        }
    }
    menu.setDefaultAction(addMenuAction(menu, QStringLiteral("edit.copy"), title));
    addMenuAction(menu, QStringLiteral("edit.copyWithHeaders"));
    if (!grid->qualifiedTable().isEmpty()) {
        addMenuAction(menu, QStringLiteral("edit.copyAsInsert"));
    }
    if (selected.size() > 1) {
        menu.addSeparator();
        addMenuAction(menu, QStringLiteral("edit.copyValue"));
    }
}
} // namespace bazashi::ui
