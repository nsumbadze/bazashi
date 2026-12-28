// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/TableTab.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/ColumnFacts.h"
#include "app/Connection.h"
#include "app/SchemaCatalog.h"
#include "app/Settings.h"
#include "ui/ColumnMenu.h"
#include "ui/DialogRunner.h"
#include "ui/GridHeader.h"
#include "ui/PlainText.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/SafetyPrompt.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// The same floor the preference has. "All" on a table smaller than this is
/// a page of this size too, so no limit below it is ever sent.
constexpr int kMinPageSize = app::Settings::kMinBrowsePageSize;

QString describe(const db::ColumnFilter& filter) {
    const QString op = QString::fromUtf8(db::toString(filter.op));
    if (!db::takesValue(filter.op)) {
        return QStringLiteral("%1 %2").arg(filter.column, op);
    }
    return QStringLiteral("%1 %2 %3").arg(filter.column, op, filter.value);
}

} // namespace

TableTab::TableTab(app::Connection* connection,
                   const QString& schema,
                   const QString& relation,
                   QWidget* parent)
    : QWidget(parent),
      m_connection(connection) {
    m_query.schema = schema;
    m_query.relation = relation;

    m_title = new QLabel(QStringLiteral("%1.%2").arg(schema, relation), this);
    makePlain(m_title);
    m_title->setObjectName(QStringLiteral("browseTitle"));

    m_paging = new QLabel(this);
    makePlain(m_paging);
    m_paging->setObjectName(QStringLiteral("browsePaging"));

    // Per tab, not per application: how many rows are worth loading depends on
    // the table in front of you, and a preference buried in a dialog is not
    // where anyone changes their mind about it.
    m_pageSize = new QComboBox(this);
    m_pageSize->setObjectName(QStringLiteral("browsePageSize"));
    m_pageSize->setToolTip(tr("Rows per page"));
    connect(m_pageSize, &QComboBox::currentIndexChanged, this, [this](int) {
        setPageSize(m_pageSize->currentData().toInt());
    });
    refreshPageSizeChoices();

    m_previous = new QToolButton(this);
    m_previous->setText(QStringLiteral("‹"));
    m_previous->setAutoRaise(true);
    m_previous->setToolTip(tr("Previous page"));
    connect(m_previous, &QToolButton::clicked, this, &TableTab::previousPage);

    m_next = new QToolButton(this);
    m_next->setText(QStringLiteral("›"));
    m_next->setAutoRaise(true);
    m_next->setToolTip(tr("Next page"));
    connect(m_next, &QToolButton::clicked, this, &TableTab::nextPage);

    // Export, over the rows it writes, for anyone who would not think to
    // right-click a cell. The tab only asks, as the menu does; enabled when
    // the command would be, once there is a result with columns.
    m_export = new QToolButton(this);
    m_export->setObjectName(QStringLiteral("resultExport"));
    m_export->setText(tr("Export\u2026"));
    m_export->setAutoRaise(true);
    m_export->setToolTip(tr("Export these rows or the whole table (Ctrl+Shift+E)"));
    m_export->setEnabled(false);
    connect(m_export, &QToolButton::clicked, this, [this] { emit exportRequested(); });

    auto* headerRow = new QWidget(this);
    headerRow->setObjectName(QStringLiteral("browseHeader"));
    auto* header = new QHBoxLayout(headerRow);
    header->setContentsMargins(10, 6, 8, 6);
    header->setSpacing(8);
    header->addWidget(m_title);
    header->addStretch(1);
    header->addWidget(m_paging);
    header->addWidget(m_pageSize);
    header->addWidget(m_previous);
    header->addWidget(m_next);
    header->addSpacing(8);
    header->addWidget(m_export);

    m_model = new ResultTableModel(this);
    m_grid = new ResultGrid(this);
    m_grid->setModel(m_model);
    m_grid->setSortingEnabled(false); // Sorted by the server, not in the view.
    m_grid->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_grid, &QWidget::customContextMenuRequested, this, &TableTab::showCellMenu);

    // Clicking a header opens that column's menu. Both questions anyone has
    // about a column -- which rows, and in what order -- are asked there, of
    // the column they are pointing at. Sorting happens on the server either
    // way, because the view holds one page: ordering the rows in front of the
    // user would order that page and silently claim to have ordered the table.
    connect(
        m_grid->horizontalHeader(), &QHeaderView::sectionClicked, this, &TableTab::openColumnMenu);

    m_status = new QLabel(this);
    makePlain(m_status);
    m_status->setObjectName(QStringLiteral("browseStatus"));

    // Only present when there is something unsaved. A permanent bar with
    // "0 changes" in it is a row of chrome that never says anything.
    m_editBar = new QWidget(this);
    m_editBar->setObjectName(QStringLiteral("browseEditBar"));
    m_editSummary = new QLabel(m_editBar);
    makePlain(m_editSummary);
    m_editPreview = new QPushButton(tr("Preview SQL"), m_editBar);
    m_editApply = new QPushButton(tr("Apply"), m_editBar);
    m_editDiscard = new QPushButton(tr("Discard"), m_editBar);

    auto* editLayout = new QHBoxLayout(m_editBar);
    editLayout->setContentsMargins(10, 5, 8, 5);
    editLayout->setSpacing(6);
    editLayout->addWidget(m_editSummary);
    editLayout->addStretch(1);
    editLayout->addWidget(m_editPreview);
    editLayout->addWidget(m_editDiscard);
    editLayout->addWidget(m_editApply);
    m_editBar->hide();

    connect(m_editPreview, &QPushButton::clicked, this, &TableTab::showEditPreview);
    connect(m_editApply, &QPushButton::clicked, this, &TableTab::applyPendingEdits);
    connect(m_editDiscard, &QPushButton::clicked, this, &TableTab::discardPendingEdits);
    connect(
        m_model, &ResultTableModel::pendingChangesChanged, this, [this](int) { refreshEditBar(); });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(headerRow);
    buildFilterBar(layout);
    layout->addWidget(m_grid, 1);
    layout->addWidget(m_editBar);
    layout->addWidget(m_status);

    if (m_connection != nullptr) {
        connect(m_connection, &app::Connection::editsApplied, this, [this](int rows) {
            m_model->discardEdits();
            m_status->setText(tr("Saved %n change(s).", nullptr, rows));
            refresh();
        });
        connect(m_connection, &app::Connection::editsFailed, this, [this](const core::Error& e) {
            // The edits are kept. Discarding the user's work because the
            // server refused it would be the worst possible response.
            m_status->setText(e.toDisplayString());
            refreshEditBar();
        });
        connect(m_connection, &app::Connection::resultStarted, this, &TableTab::onResultStarted);
        connect(m_connection, &app::Connection::rowsChunk, this, &TableTab::onRowsChunk);
        connect(m_connection, &app::Connection::resultFinished, this, &TableTab::onResultFinished);
    }

    applyTheme();
    refresh();
}

void TableTab::buildFilterBar(QVBoxLayout* layout) {
    // A named widget rather than a bare layout: without a background of its
    // own the row of controls floats over the grid with nothing marking it as
    // a toolbar, which is most of why the window reads as one flat expanse.
    m_filterBar = new QWidget(this);
    m_filterBar->setObjectName(QStringLiteral("browseFilterBar"));

    m_filterClear = new QPushButton(tr("Clear all"), m_filterBar);
    m_filterClear->setObjectName(QStringLiteral("filterClearAll"));
    m_filterClear->setAutoDefault(false);
    connect(m_filterClear, &QPushButton::clicked, this, [this] {
        const bool hadSort = !m_query.sort.isEmpty();
        m_query.sort.clear();
        if (m_query.filters.isEmpty() && !hadSort) {
            return;
        }
        m_query.filters.clear();
        m_query.offset = 0;
        refresh();
    });

    auto* bar = new QHBoxLayout(m_filterBar);
    bar->setContentsMargins(10, 5, 8, 5);
    bar->setSpacing(6);
    m_chips = new QHBoxLayout;
    m_chips->setContentsMargins(0, 0, 0, 0);
    m_chips->setSpacing(6);
    bar->addLayout(m_chips);
    bar->addStretch(1);
    bar->addWidget(m_filterClear);

    // Hidden until something is on. A bar that permanently reads "no filters"
    // is a row of chrome that never says anything, and the grid wants the
    // pixels more than the reassurance.
    m_filterBar->hide();
    layout->addWidget(m_filterBar);
}

void TableTab::rebuildFilterBar() {
    // Rebuilt rather than reconciled: there are never more than a handful of
    // chips, and a diff against the previous set is a cache to get wrong.
    //
    // deleteLater, never delete. A chip is removed by its own close button,
    // which reaches here through refresh() while Qt is still inside that
    // button's click -- and deleting the button under it is a use-after-free
    // that the button's own code walks straight into on the way back out.
    while (QLayoutItem* item = m_chips->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            // Taken out of the layout but still a child of the bar, so it
            // would otherwise sit where it was until the event loop caught up.
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    const auto addChip = [this](const QString& text, const QString& tip) {
        auto* chip = new QWidget(m_filterBar);
        chip->setObjectName(QStringLiteral("filterChip"));

        auto* label = new QLabel(text, chip);
        makePlain(label);
        label->setObjectName(QStringLiteral("filterChipText"));

        auto* remove = new QToolButton(chip);
        remove->setObjectName(QStringLiteral("filterChipClose"));
        remove->setText(QStringLiteral("✕"));
        remove->setAutoRaise(true);
        remove->setToolTip(tip);

        auto* row = new QHBoxLayout(chip);
        row->setContentsMargins(8, 1, 3, 1);
        row->setSpacing(5);
        row->addWidget(label);
        row->addWidget(remove);
        m_chips->addWidget(chip);
        return remove;
    };

    for (int index = 0; index < m_query.filters.size(); ++index) {
        QToolButton* remove =
            addChip(describe(m_query.filters.at(index)), tr("Remove this filter"));
        connect(remove, &QToolButton::clicked, this, [this, index] {
            if (index >= m_query.filters.size()) {
                return;
            }
            m_query.filters.removeAt(index);
            m_query.offset = 0;
            refresh();
        });
    }

    if (!m_query.sort.isEmpty()) {
        const db::ColumnSort& sort = m_query.sort.first();
        QToolButton* remove =
            addChip(tr("sorted by %1 %2")
                        .arg(sort.column,
                             sort.direction == db::SortDirection::Ascending ? QStringLiteral("↑")
                                                                            : QStringLiteral("↓")),
                    tr("Back to the server's own order"));
        connect(remove, &QToolButton::clicked, this, &TableTab::clearSort);
    }

    const bool anything = !m_query.filters.isEmpty() || !m_query.sort.isEmpty();
    m_filterClear->setVisible(m_query.filters.size() + m_query.sort.size() > 1);
    m_filterBar->setVisible(anything);
}

void TableTab::applyColumnFacts() {
    if (m_model->columnCount() == 0 || (!m_columnsLoaded && !m_foreignKeysLoaded)) {
        return;
    }
    m_model->setColumnFacts(
        app::tableColumnFacts(m_model->columns(), m_tableColumns, m_foreignKeys));
}

void TableTab::updateHeaderMarks() {
    GridHeader* header = m_grid->columnHeader();
    if (header == nullptr) {
        return;
    }

    QSet<int> filtered;
    int sorted = -1;
    db::SortDirection direction = db::SortDirection::Ascending;

    const QList<db::ColumnMeta>& columns = m_model->columns();
    for (int section = 0; section < columns.size(); ++section) {
        const QString& name = columns.at(section).name;
        for (const db::ColumnFilter& filter : m_query.filters) {
            if (filter.column == name) {
                filtered.insert(section);
                break;
            }
        }
        if (!m_query.sort.isEmpty() && m_query.sort.first().column == name) {
            sorted = section;
            direction = m_query.sort.first().direction;
        }
    }

    header->setFilteredColumns(filtered);
    header->setSortedColumn(sorted, direction);
}

ColumnMenu* TableTab::columnMenu() {
    if (m_columnMenu == nullptr) {
        m_columnMenu = new ColumnMenu(this);
        connect(m_columnMenu, &ColumnMenu::filterRequested, this, &TableTab::setColumnFilter);
        connect(m_columnMenu, &ColumnMenu::filterCleared, this, &TableTab::clearColumnFilter);
        connect(m_columnMenu, &ColumnMenu::sortRequested, this, &TableTab::setSort);
        connect(m_columnMenu, &ColumnMenu::sortCleared, this, &TableTab::clearSort);
    }
    return m_columnMenu;
}

void TableTab::openColumnMenu(int section) {
    if (section < 0 || section >= m_model->columns().size()) {
        return;
    }
    const db::ColumnMeta& column = m_model->columns().at(section);

    ColumnMenu::State state;
    state.column = column.name;
    state.kind = db::columnKind(column.typeOid);
    for (const db::ColumnFilter& filter : m_query.filters) {
        if (filter.column == column.name) {
            state.hasFilter = true;
            state.filter = filter;
            break;
        }
    }
    if (!m_query.sort.isEmpty() && m_query.sort.first().column == column.name) {
        state.hasSort = true;
        state.sort = m_query.sort.first().direction;
    }

    // Under the section it belongs to, so the panel and the column it is about
    // are the same place on the screen.
    QHeaderView* header = m_grid->horizontalHeader();
    const int left = header->sectionViewportPosition(section);
    columnMenu()->popUp(state, header->mapToGlobal(QPoint(left, header->height())));
}

void TableTab::addFilter(const db::ColumnFilter& filter) {
    m_query.filters.append(filter);
    // Back to the first page: staying on page 4 of a result that no longer has
    // four pages shows an empty grid and looks like the filter matched nothing.
    m_query.offset = 0;
    refresh();
}

void TableTab::setColumnFilter(const db::ColumnFilter& filter) {
    for (db::ColumnFilter& existing : m_query.filters) {
        if (existing.column == filter.column) {
            if (existing.op == filter.op && existing.value == filter.value) {
                return;
            }
            existing = filter;
            m_query.offset = 0;
            refresh();
            return;
        }
    }
    addFilter(filter);
}

void TableTab::clearColumnFilter(const QString& column) {
    const qsizetype removed = m_query.filters.removeIf(
        [&column](const db::ColumnFilter& filter) { return filter.column == column; });
    if (removed == 0) {
        return;
    }
    m_query.offset = 0;
    refresh();
}

void TableTab::clearFilters() {
    if (m_query.filters.isEmpty()) {
        return;
    }
    m_query.filters.clear();
    m_query.offset = 0;
    refresh();
}

void TableTab::toggleSort(const QString& column) {
    if (column.isEmpty()) {
        return;
    }

    if (!m_query.sort.isEmpty() && m_query.sort.first().column == column) {
        if (m_query.sort.first().direction == db::SortDirection::Ascending) {
            m_query.sort.first().direction = db::SortDirection::Descending;
        } else {
            // Third click clears it. Without this there is no way back to the
            // server's own order once a column has been clicked.
            m_query.sort.clear();
        }
    } else {
        m_query.sort = {
            db::ColumnSort{.column = column, .direction = db::SortDirection::Ascending}};
    }
    refresh();
}

void TableTab::setSort(const QString& column, db::SortDirection direction) {
    if (column.isEmpty()) {
        return;
    }
    if (!m_query.sort.isEmpty() && m_query.sort.first().column == column &&
        m_query.sort.first().direction == direction) {
        return;
    }
    m_query.sort = {db::ColumnSort{.column = column, .direction = direction}};
    // Not back to the first page: the rows are the same rows in another order,
    // and a re-sort that also teleports you to the top of a table you were
    // three pages into loses your place for no reason.
    refresh();
}

void TableTab::clearSort() {
    if (m_query.sort.isEmpty()) {
        return;
    }
    m_query.sort.clear();
    refresh();
}

void TableTab::nextPage() {
    if (m_totalRows >= 0 && m_query.offset + m_query.limit >= m_totalRows) {
        return;
    }
    m_query.offset += m_query.limit;
    refresh();
}

void TableTab::previousPage() {
    if (m_query.offset == 0) {
        return;
    }
    m_query.offset = qMax(0, m_query.offset - m_query.limit);
    refresh();
}

void TableTab::refreshPageSizeChoices() {
    // The steps are rebuilt once the total is known, because a fixed ladder is
    // wrong at both ends: 5000 is a small page of a fourteen-thousand-row
    // table, and every step above the total is an option that does nothing.
    const int current = m_query.limit;
    QSignalBlocker blocker(m_pageSize);
    m_pageSize->clear();

    for (const int size : {500, 1000, 5000, 20000, 50000}) {
        if (m_totalRows >= 0 && size > m_totalRows && size != current) {
            break;
        }
        m_pageSize->addItem(tr("%L1 rows").arg(size), size);
    }

    // "All" only while the whole table still fits the memory budget in
    // docs/07-performance-budgets.md. Offering it on a ten-million-row table
    // would be offering to hang the application.
    if (m_totalRows >= 0 && m_totalRows <= kAllRowsCeiling) {
        // A table smaller than the floor is read with a page of the floor's
        // size, which is all of it: "All 37 rows" is the 500-row step, named
        // for what it shows.
        const int all = static_cast<int>(qMax(m_totalRows, qint64{kMinPageSize}));
        const QString label = tr("All %L1 rows").arg(qMax(m_totalRows, qint64{1}));
        if (const int existing = m_pageSize->findData(all); existing >= 0) {
            if (all > m_totalRows) {
                m_pageSize->setItemText(existing, label);
            }
        } else {
            m_pageSize->addItem(label, all);
        }
    }

    // A page size nothing above offered: one from the preferences, say. Never
    // one below the floor -- setPageSize() refuses those.
    if (m_pageSize->findData(current) < 0 && current >= kMinPageSize) {
        m_pageSize->addItem(tr("%L1 rows").arg(current), current);
    }
    m_pageSize->setCurrentIndex(m_pageSize->findData(current));
}

void TableTab::setPageSize(int rows) {
    if (rows <= 0) {
        return;
    }
    // Raised rather than refused, so a smaller request still means "the
    // smallest page there is".
    rows = qMax(rows, kMinPageSize);
    if (rows == m_query.limit) {
        return;
    }
    m_query.limit = rows;
    m_query.offset = 0;

    // The control follows the query rather than the other way round, so a page
    // size set from preferences or restored with the workspace shows up here
    // instead of leaving the combo claiming something else.
    refreshPageSizeChoices();
    refresh();
}

void TableTab::refresh() {
    if (m_connection == nullptr || !m_connection->isOpen()) {
        return;
    }

    // The rows on screen are the last true answer, so they stay until the
    // next one arrives -- see swapInResult(). Emptying the model here is what
    // made every sort and every filter blank the table and repaint it.
    m_incomingColumns.clear();
    m_swapped = false;

    // Asked for by description. The connection composes the SQL, because the
    // quoting and paging syntax are engine specific and this is the interface.
    m_pageOutstanding = true;
    m_countOutstanding = true;
    m_pageExecution = m_connection->browsePage(m_query);
    if (m_pageExecution == 0) {
        m_pageOutstanding = false;
        m_countOutstanding = false;
        return;
    }
    // The count goes to the metadata session so a slow count(*) on a large
    // table does not hold up the page of rows the user is waiting to see.
    m_countExecution = m_connection->browseCount(m_query);

    m_status->setText(tr("Loading…"));
    updatePagingLabel();

    // Asked for once. The keys do not change while a tab is open, and asking
    // again on every page would be a catalog query per click of Next.
    // The primary key decides whether this grid can be edited at all, so it is
    // fetched once alongside the foreign keys.
    if (!m_columnsLoaded && m_columnExecution == 0) {
        m_columnChunks.clear();
        m_columnExecution = m_connection->requestColumns(m_query.schema, m_query.relation);
    }

    if (!m_foreignKeysLoaded && m_foreignKeyExecution == 0) {
        m_foreignKeyChunks.clear();
        m_foreignKeyExecution = m_connection->requestForeignKeys(m_query.schema, m_query.relation);
    }
}

void TableTab::swapInResult() {
    if (m_swapped) {
        return;
    }
    m_swapped = true;

    // Same columns means the same table in another order or with fewer rows,
    // so the widths the user dragged are still the right widths and the
    // column they scrolled to is still the column they were looking at.
    // Re-fitting there is the other half of the flicker.
    QStringList incoming;
    incoming.reserve(m_incomingColumns.size());
    for (const db::ColumnMeta& column : m_incomingColumns) {
        incoming.append(column.name);
    }
    QStringList current;
    current.reserve(m_model->columns().size());
    for (const db::ColumnMeta& column : m_model->columns()) {
        current.append(column.name);
    }
    const bool sameShape = !incoming.isEmpty() && incoming == current;

    const int horizontal = m_grid->horizontalScrollBar()->value();
    if (!sameShape) {
        m_grid->resetFitState();
    }
    m_model->beginResult(m_incomingColumns);
    applyColumnFacts();
    m_export->setEnabled(m_model->columnCount() > 0);
    if (sameShape) {
        m_grid->horizontalScrollBar()->setValue(horizontal);
    }
    updateHeaderMarks();
}

void TableTab::showCellMenu(const QPoint& position) {
    const QModelIndex index = m_grid->indexAt(position);
    if (!index.isValid()) {
        return;
    }
    if (index.column() >= m_model->columns().size()) {
        return;
    }

    QMenu menu(this);
    m_grid->addCopyActions(menu);
    menu.addSeparator();
    const QString column = m_model->columns().at(index.column()).name;
    const QString value = index.data(Qt::DisplayRole).toString();
    const bool isNull = index.data(ResultTableModel::kIsNullRole).toBool();

    const std::optional<app::ForeignKeyInfo> key = app::followableKeyFor(m_foreignKeys, column);
    if (key.has_value() && !isNull) {
        // NULL references nothing, so there is nowhere to go. Offering the
        // jump anyway would open a tab filtered to a row that cannot exist.
        QAction* follow =
            menu.addAction(tr("Go to %1.%2").arg(key->referencedSchema, key->referencedRelation));
        connect(follow, &QAction::triggered, this, [this, key, value] {
            emit followRequested(key->referencedSchema,
                                 key->referencedRelation,
                                 db::ColumnFilter{.column = key->referencedColumn,
                                                  .op = db::FilterOperator::Equals,
                                                  .value = value});
        });
        menu.addSeparator();
    }

    QAction* filterHere = menu.addAction(tr("Filter this column to this value"));
    filterHere->setEnabled(!isNull);
    connect(filterHere, &QAction::triggered, this, [this, column, value] {
        setColumnFilter(
            db::ColumnFilter{.column = column, .op = db::FilterOperator::Equals, .value = value});
    });

    menu.exec(m_grid->viewport()->mapToGlobal(position));
}

void TableTab::onResultStarted(quint64 id, const QList<db::ColumnMeta>& columns) {
    if (id != m_pageExecution) {
        return;
    }
    // Held, not applied. The grid still shows the previous page until there is
    // something to replace it with.
    m_incomingColumns = columns;
}

void TableTab::onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk) {
    if (id == m_foreignKeyExecution) {
        m_foreignKeyChunks.append(chunk);
        return;
    }
    if (id == m_columnExecution) {
        m_columnChunks.append(chunk);
        return;
    }
    if (id == m_countExecution) {
        // One row, one column: the total.
        bool ok = false;
        const long long total = chunk->value(0, 0).text.toLongLong(&ok);
        m_totalRows = ok ? total : -1;
        refreshPageSizeChoices();
        updatePagingLabel();
        return;
    }
    if (id != m_pageExecution) {
        return;
    }
    swapInResult();
    m_model->appendChunk(chunk);
    m_grid->fitColumnsOnce();
}

void TableTab::onResultFinished(quint64 id, const db::CommandSummary& summary) {
    if (id == m_columnExecution) {
        m_columnExecution = 0;
        if (!summary.error.isError()) {
            m_columnsLoaded = true;
            m_tableColumns = app::parseColumns(m_columnChunks);
            m_identityColumns.clear();
            for (const app::ColumnInfo& column : m_tableColumns) {
                if (column.isPrimaryKey) {
                    m_identityColumns.append(column.name);
                }
            }
            // Read-only connections stay read-only here too. The server would
            // refuse the write anyway; offering an editable cell that cannot
            // be saved is a promise the connection has already declined.
            const bool editable = !m_identityColumns.isEmpty() && !m_connection->config().readOnly;
            m_model->setEditable(editable, m_identityColumns);

            // The model being editable is not the same as the grid letting
            // anyone edit it. The view starts with no edit triggers at all --
            // which is right for a console result and, until now, silently
            // meant that a browse tab with a perfectly good primary key could
            // not be edited by double-click, by F2, or by typing.
            m_grid->setEditTriggers(editable ? QAbstractItemView::DoubleClicked |
                                                   QAbstractItemView::EditKeyPressed |
                                                   QAbstractItemView::AnyKeyPressed
                                             : QAbstractItemView::NoEditTriggers);
            m_editable = editable;
            refreshEditBar();
            applyColumnFacts();
        }
        m_columnChunks.clear();
        return;
    }
    if (id == m_foreignKeyExecution) {
        m_foreignKeyExecution = 0;
        // A catalog query that failed costs the user the jump, not the page.
        if (!summary.error.isError()) {
            m_foreignKeysLoaded = true;
            m_foreignKeys = app::parseForeignKeys(m_foreignKeyChunks);
            applyColumnFacts();
        }
        m_foreignKeyChunks.clear();
        return;
    }
    if (id == m_countExecution) {
        m_countExecution = 0;
        m_countOutstanding = false;
        announceIfSettled();
        return;
    }
    if (id != m_pageExecution) {
        return;
    }
    m_pageExecution = 0;
    // A page with no rows at all never reached swapInResult() through a chunk,
    // and "your filter matched nothing" has to empty the grid rather than
    // leave the previous rows sitting under it.
    swapInResult();
    m_model->endResult(summary);

    if (summary.error.isError()) {
        m_status->setText(summary.error.toDisplayString());
    } else {
        const double milliseconds = static_cast<double>(summary.execution.count()) / 1000.0;
        m_status->setText(tr("%1 rows · %2 ms")
                              .arg(QLocale().toString(static_cast<qlonglong>(rowsLoaded())))
                              .arg(milliseconds, 0, 'f', 1));
    }
    updatePagingLabel();
    emit titleHintChanged(m_query.relation);
    m_pageOutstanding = false;
    announceIfSettled();
}

void TableTab::announceIfSettled() {
    if (!m_pageOutstanding && !m_countOutstanding) {
        emit refreshed();
    }
}

int TableTab::rowsLoaded() const {
    return m_model->rowCount();
}

void TableTab::updatePagingLabel() {
    const int first = m_query.offset + 1;
    const int last = m_query.offset + rowsLoaded();

    if (rowsLoaded() == 0) {
        m_paging->setText(m_totalRows == 0 ? tr("no rows") : tr("—"));
    } else if (m_totalRows >= 0) {
        m_paging->setText(tr("%1–%2 of %3")
                              .arg(QLocale().toString(first),
                                   QLocale().toString(last),
                                   QLocale().toString(static_cast<qlonglong>(m_totalRows))));
    } else {
        // The count has not arrived. Saying "of ?" is better than guessing a
        // total from the page in hand.
        m_paging->setText(tr("%1–%2").arg(QLocale().toString(first), QLocale().toString(last)));
    }

    m_previous->setEnabled(m_query.offset > 0);
    m_next->setEnabled(m_totalRows < 0 || m_query.offset + m_query.limit < m_totalRows);
    // Columns rather than rows, as data.export asks: a filter that matched
    // nothing still leaves a result worth writing out.
    m_export->setEnabled(m_model->columnCount() > 0);

    rebuildFilterBar();
    updateHeaderMarks();
}

int TableTab::pendingEditCount() const {
    return m_model->pendingCount();
}

void TableTab::refreshEditBar() {
    const int count = m_model->pendingCount();

    // Why a table cannot be edited is worth a sentence. Cells that simply do
    // nothing when double-clicked look like a broken grid, and the two reasons
    // -- no primary key, and a read-only connection -- have different answers.
    if (count == 0 && !m_editable && m_columnExecution == 0) {
        m_editBar->setVisible(true);
        m_editApply->setVisible(false);
        m_editPreview->setVisible(false);
        m_editDiscard->setVisible(false);
        m_editSummary->setText(
            m_connection != nullptr && m_connection->config().readOnly
                ? tr("This connection is read-only, so the grid is too.")
                : tr("No primary key, so no row can be addressed on its own — edit through a "
                     "query console, where you write the WHERE clause yourself."));
        return;
    }

    m_editApply->setVisible(true);
    m_editPreview->setVisible(true);
    m_editDiscard->setVisible(true);
    m_editBar->setVisible(count > 0);
    m_editSummary->setText(tr("%n unsaved change(s)", nullptr, count));

    // Apply is off while a set is already going out: sending a second set
    // against rows the first is rewriting is how two half-applied edits meet.
    const bool busy = m_connection != nullptr && m_connection->isApplyingChanges();
    m_editApply->setEnabled(count > 0 && !busy);
    m_editPreview->setEnabled(count > 0);
    m_editDiscard->setEnabled(count > 0 && !busy);
}

void TableTab::discardPendingEdits() {
    m_model->discardEdits();
    refreshEditBar();
}

void TableTab::applyPendingEdits() {
    if (m_connection == nullptr || m_model->pendingCount() == 0) {
        return;
    }
    const db::ChangeSet changes = m_model->pendingChanges(m_query.schema, m_query.relation);
    if (changes.isEmpty()) {
        return;
    }
    // A cell edited on a production connection is an UPDATE on production. A
    // plan that cannot be used has no statements, and applyChanges says why.
    QStringList statements;
    for (const db::BoundStatement& statement :
         app::Connection::previewChanges(changes).statements) {
        statements.append(statement.sql);
    }
    if (!confirmStatements(this, m_connection->config(), statements)) {
        return;
    }
    m_status->setText(tr("Saving\u2026"));
    static_cast<void>(m_connection->applyChanges(changes));
    refreshEditBar();
}

void TableTab::showEditPreview() {
    const db::ChangeSet changes = m_model->pendingChanges(m_query.schema, m_query.relation);
    const db::EditPlan plan = app::Connection::previewChanges(changes);

    QString text;
    if (!plan.isUsable()) {
        text = tr("These changes cannot be applied: %1.")
                   .arg(QString::fromUtf8(db::toString(plan.refusal)));
    } else {
        // The values are shown beside the statement rather than pasted into
        // it. Interpolating them for display would show SQL that is not the
        // SQL being run, which is the one thing a preview must not do.
        QStringList blocks;
        blocks.reserve(plan.statements.size());
        for (const db::BoundStatement& statement : plan.statements) {
            QString block = statement.sql + QStringLiteral(";");
            for (int i = 0; i < statement.parameters.size(); ++i) {
                const auto& parameter = statement.parameters.at(i);
                block += QStringLiteral("\n  $%1 = %2")
                             .arg(i + 1)
                             .arg(parameter.has_value()
                                      ? QStringLiteral("'%1'").arg(QString::fromUtf8(*parameter))
                                      : QStringLiteral("NULL"));
            }
            blocks.append(block);
        }
        text = blocks.join(QStringLiteral("\n\n"));
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Changes to apply"));
    auto* view = new QPlainTextEdit(text, &dialog);
    view->setReadOnly(true);
    QFont mono(Typography::shared().monoFamily);
    view->setFont(mono);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::accept);

    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(view);
    layout->addWidget(buttons);
    dialog.resize(680, 420);
    static_cast<void>(runDialog(dialog));
}

void TableTab::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();
    const Typography& type = Typography::shared();

    setStyleSheet(
        QStringLiteral("QLabel#browseTitle { color: %1; font-family: \"%4\"; font-weight: 600; }"
                       "QLabel#browsePaging { color: %2; font-family: \"%4\"; }"
                       "QLabel#browseStatus { color: %2; background: %3; "
                       "border-top: 1px solid %5; padding: 4px 10px; }"
                       // A chip is a filter you can see and take off again. Outlined in
                       // the accent rather than filled with it: a row of filled blocks
                       // above the grid competes with the data for the eye, and the
                       // colour is there to say "this is why you are seeing these rows",
                       // not to be the loudest thing in the window.
                       "QWidget#filterChip { background: %7; border: 1px solid %6; }"
                       "QLabel#filterChipText { color: %6; background: transparent; "
                       "font-family: \"%4\"; }"
                       "QToolButton#filterChipClose { background: transparent; color: %2; "
                       "border: none; padding: 0 2px; }"
                       "QToolButton#filterChipClose:hover { color: %8; }"
                       "QPushButton#filterClearAll { background: transparent; color: %2; "
                       "border: none; padding: 3px 8px; }"
                       "QPushButton#filterClearAll:hover { color: %8; }")
            .arg(palette.foreground.name(),
                 palette.muted.name(),
                 palette.surface.name(),
                 type.monoFamily,
                 palette.border.name(),
                 palette.accent.name(),
                 palette.surfaceAlt.name(),
                 palette.error.name()));
    m_grid->applyTheme();
    if (m_columnMenu != nullptr) {
        m_columnMenu->applyTheme();
    }
}

} // namespace bazashi::ui
