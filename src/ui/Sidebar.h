// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QWidget>

#include "ui/SchemaTreeModel.h"

class QLabel;
class QLineEdit;
class QToolButton;
class QTreeView;

namespace bazashi::app {
class CommandRegistry;
class Connection;
} // namespace bazashi::app

namespace bazashi::ui {

class EmptyState;

/// The connections panel: title, toolbar, filter and the schema tree.
///
/// Extracted from MainWindow, which had grown past two thousand lines by
/// holding this along with tabs, commands, the workspace and every dialog. The
/// panel is cohesive on its own -- it owns one model, one view and the three
/// controls above them -- and pulling it out is what lets it be tested without
/// standing up a window.
///
/// It does not open tabs, run commands or show menus. It says what the user
/// did and what is selected; the window decides what that means.
class Sidebar : public QWidget {
    Q_OBJECT

public:
    explicit Sidebar(app::CommandRegistry& commands, QWidget* parent = nullptr);

    [[nodiscard]] SchemaTreeModel* model() const noexcept { return m_model; }
    [[nodiscard]] QTreeView* view() const noexcept { return m_tree; }
    [[nodiscard]] QLineEdit* filterField() const noexcept { return m_filter; }

    /// The connection whose row -- or whose schema, relation or column -- is
    /// selected. Null when nothing is.
    [[nodiscard]] app::Connection* selectedConnection() const;
    /// The relation selected, with an empty `relation` when none is.
    [[nodiscard]] SchemaTreeModel::RelationRef selectedRelation() const;

    /// Reveals the filter box and puts the cursor in it.
    void focusFilter();
    /// Shows or hides the empty state, given whether there are connections.
    void setHasConnections(bool any);
    /// Re-asks the registry which toolbar buttons are usable.
    void refreshCommandStates();

signals:
    /// A relation was double-clicked. The window opens the browse tab.
    void browseRequested(app::Connection* connection, QString schema, QString relation);
    /// A node with a preview statement was double-clicked.
    void consoleRequested(app::Connection* connection, QString sql);
    /// The tree's selection moved.
    void selectionChanged();
    /// A right-click, in the tree's own coordinates.
    void menuRequested(QPoint position);
    /// A node failed to load; the window puts it on the status bar.
    void loadFailed(QString node, QString message);
    /// "?" was pressed with the tree focused.
    void helpRequested();

private:
    [[nodiscard]] QWidget* buildHeader();
    void applyFilter(const QString& query);
    /// Hides what does not match, keeping the ancestors of what does. Only
    /// loaded nodes can be filtered: the tree fetches on expand, and one
    /// keystroke must not become a hundred catalog queries.
    bool filterNode(const QModelIndex& index, const QString& query, bool ancestorMatched);

    app::CommandRegistry& m_commands;
    SchemaTreeModel* m_model = nullptr;
    QTreeView* m_tree = nullptr;
    QLabel* m_title = nullptr;
    QLineEdit* m_filter = nullptr;
    EmptyState* m_empty = nullptr;
    QList<QToolButton*> m_buttons;
};

} // namespace bazashi::ui
