// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>
#include <QWidget>

#include "app/SchemaCatalog.h"
#include "db/api/ResultChunk.h"
#include "db/api/TableQuery.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

class ResultGrid;
class ResultTableModel;

/// Browsing one relation without writing SQL.
///
/// The state is a `db::TableQuery`, not a string of SQL. That is the whole
/// point: clicking a column header changes one field and re-runs, where a
/// generated `ORDER BY` pasted into an editor would have to be found and
/// edited by hand -- and would be lost the moment the user changed a filter.
///
/// Two statements go out per refresh: the page, on the query session, and the
/// row count, on the metadata session so it does not queue behind the rows it
/// is counting.
class TableTab : public QWidget {
    Q_OBJECT

public:
    TableTab(app::Connection* connection,
             const QString& schema,
             const QString& relation,
             QWidget* parent = nullptr);

    [[nodiscard]] app::Connection* connection() const noexcept { return m_connection; }
    [[nodiscard]] const db::TableQuery& query() const noexcept { return m_query; }
    /// The page on show. See QueryTab::resultModel().
    [[nodiscard]] ResultTableModel* resultModel() const noexcept { return m_model; }

    /// Re-runs with the current query. Safe to call while one is in flight;
    /// the older result is ignored by id.
    void refresh();

    /// Sorting by a column, replacing whatever sort was there. Clicking the
    /// same column again reverses it, and a third click clears it -- returning
    /// to the server's own order rather than leaving no way back.
    void toggleSort(const QString& column);

    void addFilter(const db::ColumnFilter& filter);
    void clearFilters();

    void nextPage();
    void previousPage();
    void setPageSize(int rows);

    [[nodiscard]] int rowsLoaded() const;

    /// The relation's foreign keys, once the catalog query has answered.
    [[nodiscard]] const QList<app::ForeignKeyInfo>& foreignKeys() const noexcept {
        return m_foreignKeys;
    }
    /// -1 until the count comes back.
    [[nodiscard]] long long totalRows() const noexcept { return m_totalRows; }

    void applyTheme();

    /// Applies the queued edits. Exposed so tests drive the same path the
    /// Apply button does.
    void applyPendingEdits();
    void discardPendingEdits();
    [[nodiscard]] int pendingEditCount() const;
    /// The columns that address a row, empty when the relation has no primary
    /// key -- which is also what makes the grid read-only.
    [[nodiscard]] QStringList identityColumns() const { return m_identityColumns; }
    /// Whether a user can actually start an edit in the grid. Not the same
    /// question as whether the model would accept one.
    [[nodiscard]] bool isEditable() const noexcept { return m_editable; }

signals:
    void titleHintChanged(const QString& hint);

    /// The user asked to write these rows to a file. The window owns the
    /// export command, so the tab asks rather than opening a dialog itself --
    /// the same route the palette and the shortcut take.
    void exportRequested();

    /// Both halves of a refresh have landed: the page and the row count.
    ///
    /// Two statements go out per refresh and they finish in either order, so
    /// "the page arrived" is not the same as "this tab is showing a consistent
    /// answer". Anything that reads totalRows() beside rowsLoaded() -- the
    /// paging footer, and every test here -- needs the pair.
    void refreshed();

    /// The user followed a foreign key. The window opens the referenced
    /// relation filtered to the referenced row -- the tab does not open tabs.
    void followRequested(const QString& schema,
                         const QString& relation,
                         const bazashi::db::ColumnFilter& filter);

private:
    void buildFilterBar(QVBoxLayout* layout);
    void onResultStarted(quint64 id, const QList<db::ColumnMeta>& columns);
    void onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk);
    void onResultFinished(quint64 id, const db::CommandSummary& summary);
    void applyPendingFilter();
    void showCellMenu(const QPoint& position);
    /// Distinct rows touched by the selection, for the menu's wording.
    [[nodiscard]] int selectedRowCount() const;
    void showEditPreview();
    void refreshEditBar();
    void announceIfSettled();
    void updatePagingLabel();
    /// Rebuilds the page-size steps around the relation's actual size.
    void refreshPageSizeChoices();

    /// The largest table this offers to load in one page. Above it, "All" is
    /// an offer to hang the application -- see docs/07-performance-budgets.md.
    static constexpr qint64 kAllRowsCeiling = 200000;
    void refreshColumnChoices();

    app::Connection* m_connection = nullptr;
    db::TableQuery m_query;

    quint64 m_pageExecution = 0;
    quint64 m_countExecution = 0;
    long long m_totalRows = -1;
    bool m_pageOutstanding = false;
    bool m_countOutstanding = false;
    quint64 m_foreignKeyExecution = 0;
    quint64 m_columnExecution = 0;
    QList<db::ResultChunkPtr> m_columnChunks;
    QStringList m_identityColumns;
    /// Whether the grid accepts edits. Kept beside the model's own flag
    /// because the bar explains the reason when it does not.
    bool m_editable = false;
    QList<app::ForeignKeyInfo> m_foreignKeys;
    QList<db::ResultChunkPtr> m_foreignKeyChunks;
    QString m_countText;

    QLabel* m_title = nullptr;
    QLabel* m_paging = nullptr;
    QComboBox* m_pageSize = nullptr;
    QToolButton* m_previous = nullptr;
    QToolButton* m_next = nullptr;
    QComboBox* m_filterColumn = nullptr;
    QComboBox* m_filterOperator = nullptr;
    QLineEdit* m_filterValue = nullptr;
    QPushButton* m_filterApply = nullptr;
    QLabel* m_activeFilters = nullptr;
    QPushButton* m_filterClear = nullptr;
    ResultGrid* m_grid = nullptr;
    ResultTableModel* m_model = nullptr;
    QLabel* m_status = nullptr;
    QWidget* m_editBar = nullptr;
    QLabel* m_editSummary = nullptr;
    QPushButton* m_editPreview = nullptr;
    QPushButton* m_editApply = nullptr;
    QPushButton* m_editDiscard = nullptr;
};

} // namespace bazashi::ui
