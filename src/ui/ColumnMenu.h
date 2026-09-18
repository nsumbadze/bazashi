// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QWidget>

#include "db/api/ColumnKind.h"
#include "db/api/TableQuery.h"

class QComboBox;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QPushButton;

namespace bazashi::ui {

/// What a column header opens: search this column, or order by it.
///
/// One panel rather than two places, because both questions are about the
/// column under the pointer and both used to be asked somewhere else -- the
/// filter in a row of three combo boxes above the grid, which never said which
/// column you were looking at, and the sort by clicking the header and hoping
/// the third click got you back.
///
/// It reports what the user asked for and decides nothing: the tab owns the
/// query. Nothing here composes SQL; the value goes out as a bound parameter
/// the way it always has.
class ColumnMenu : public QWidget {
    Q_OBJECT

public:
    /// What the column already has on it, so the panel opens showing the
    /// truth rather than a blank form over a filtered column.
    struct State {
        QString column;
        db::ColumnKind kind = db::ColumnKind::Other;
        bool hasFilter = false;
        db::ColumnFilter filter;
        bool hasSort = false;
        db::SortDirection sort = db::SortDirection::Ascending;
    };

    explicit ColumnMenu(QWidget* parent = nullptr);

    /// Opens under `below`, nudged so it stays on the screen.
    void popUp(const State& state, const QPoint& below);

    void applyTheme();

    [[nodiscard]] QLineEdit* valueField() const noexcept { return m_value; }
    [[nodiscard]] QComboBox* operatorField() const noexcept { return m_operator; }

protected:
    /// Return applies, from anywhere in the panel.
    ///
    /// Handled here rather than on the value box, because the box is disabled
    /// for IS NULL and a disabled widget never sees the key -- which left the
    /// two operators that take no value applicable only by mouse. QLineEdit
    /// ignores Return after emitting `returnPressed`, so listening to both
    /// would apply the filter twice.
    void keyPressEvent(QKeyEvent* event) override;

signals:
    /// Replaces whatever filter this column had, rather than adding a second
    /// one: typing again in the same box is a correction, not another AND.
    void filterRequested(const bazashi::db::ColumnFilter& filter);
    void filterCleared(const QString& column);
    void sortRequested(const QString& column, bazashi::db::SortDirection direction);
    void sortCleared();

private:
    void apply();
    void syncValueField();

    QString m_column;

    QLabel* m_title = nullptr;
    QComboBox* m_operator = nullptr;
    QLineEdit* m_value = nullptr;
    QPushButton* m_apply = nullptr;
    QPushButton* m_clear = nullptr;
    /// Menu rows, not tool buttons: a QToolButton centres its text whatever
    /// the sheet says, and three centred rows under a left-aligned search box
    /// is a panel with no left edge.
    QPushButton* m_ascending = nullptr;
    QPushButton* m_descending = nullptr;
    QPushButton* m_unsorted = nullptr;
};

} // namespace bazashi::ui
