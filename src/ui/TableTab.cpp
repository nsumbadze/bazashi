// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/TableTab.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <array>

#include "app/Connection.h"
#include "ui/ResultGrid.h"
#include "ui/ResultTableModel.h"
#include "ui/Theme.h"

namespace bazashi::ui {
namespace {

/// The operators offered, in the order they are offered. Equality first
/// because it is what people reach for; the two null tests last because they
/// are the ones that take no value.
constexpr std::array<db::FilterOperator, 10> kOperators = {
    db::FilterOperator::Equals,
    db::FilterOperator::NotEquals,
    db::FilterOperator::Contains,
    db::FilterOperator::StartsWith,
    db::FilterOperator::LessThan,
    db::FilterOperator::LessOrEqual,
    db::FilterOperator::GreaterThan,
    db::FilterOperator::GreaterOrEqual,
    db::FilterOperator::IsNull,
    db::FilterOperator::IsNotNull,
};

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
    m_title->setObjectName(QStringLiteral("browseTitle"));

    m_paging = new QLabel(this);
    m_paging->setObjectName(QStringLiteral("browsePaging"));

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

    auto* header = new QHBoxLayout;
    header->setContentsMargins(10, 6, 8, 6);
    header->setSpacing(8);
    header->addWidget(m_title);
    header->addStretch(1);
    header->addWidget(m_paging);
    header->addWidget(m_previous);
    header->addWidget(m_next);

    m_model = new ResultTableModel(this);
    m_grid = new ResultGrid(this);
    m_grid->setModel(m_model);
    m_grid->setSortingEnabled(false); // Sorted by the server, not in the view.

    // Clicking a header sorts on the server, because the view only holds one
    // page: sorting the rows in front of the user would order that page and
    // silently claim to have ordered the table.
    connect(m_grid->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int section) {
        if (section >= 0 && section < m_model->columns().size()) {
            toggleSort(m_model->columns().at(section).name);
        }
    });

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("browseStatus"));

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(header);
    buildFilterBar(layout);
    layout->addWidget(m_grid, 1);
    layout->addWidget(m_status);

    if (m_connection != nullptr) {
        connect(m_connection, &app::Connection::resultStarted, this, &TableTab::onResultStarted);
        connect(m_connection, &app::Connection::rowsChunk, this, &TableTab::onRowsChunk);
        connect(m_connection, &app::Connection::resultFinished, this, &TableTab::onResultFinished);
    }

    applyTheme();
    refresh();
}

void TableTab::buildFilterBar(QVBoxLayout* layout) {
    m_filterColumn = new QComboBox(this);
    m_filterColumn->setMinimumWidth(150);
    m_filterColumn->setToolTip(tr("Column to filter on"));

    m_filterOperator = new QComboBox(this);
    for (const db::FilterOperator op : kOperators) {
        m_filterOperator->addItem(QString::fromUtf8(db::toString(op)), static_cast<int>(op));
    }

    m_filterValue = new QLineEdit(this);
    m_filterValue->setPlaceholderText(tr("value"));

    m_filterApply = new QPushButton(tr("Filter"), this);
    m_filterClear = new QPushButton(tr("Clear"), this);
    m_activeFilters = new QLabel(this);
    m_activeFilters->setObjectName(QStringLiteral("browseFilters"));

    // A value box for an operator that takes no value is a box that does
    // nothing, so it goes away rather than sitting there ignored.
    connect(m_filterOperator, &QComboBox::currentIndexChanged, this, [this](int) {
        const auto op = static_cast<db::FilterOperator>(m_filterOperator->currentData().toInt());
        m_filterValue->setEnabled(db::takesValue(op));
        if (!db::takesValue(op)) {
            m_filterValue->clear();
        }
    });

    connect(m_filterApply, &QPushButton::clicked, this, &TableTab::applyPendingFilter);
    connect(m_filterValue, &QLineEdit::returnPressed, this, &TableTab::applyPendingFilter);
    connect(m_filterClear, &QPushButton::clicked, this, &TableTab::clearFilters);

    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(10, 0, 8, 8);
    bar->setSpacing(6);
    bar->addWidget(m_filterColumn);
    bar->addWidget(m_filterOperator);
    bar->addWidget(m_filterValue, 1);
    bar->addWidget(m_filterApply);
    bar->addWidget(m_filterClear);
    layout->addLayout(bar);
    layout->addWidget(m_activeFilters);
}

void TableTab::applyPendingFilter() {
    if (m_filterColumn->currentText().isEmpty()) {
        return;
    }
    addFilter(db::ColumnFilter{
        .column = m_filterColumn->currentText(),
        .op = static_cast<db::FilterOperator>(m_filterOperator->currentData().toInt()),
        .value = m_filterValue->text()});
    m_filterValue->clear();
}

void TableTab::addFilter(const db::ColumnFilter& filter) {
    m_query.filters.append(filter);
    // Back to the first page: staying on page 4 of a result that no longer has
    // four pages shows an empty grid and looks like the filter matched nothing.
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

void TableTab::setPageSize(int rows) {
    if (rows <= 0 || rows == m_query.limit) {
        return;
    }
    m_query.limit = rows;
    m_query.offset = 0;
    refresh();
}

void TableTab::refresh() {
    if (m_connection == nullptr || !m_connection->isOpen()) {
        return;
    }

    m_model->clear();
    m_grid->resetFitState();

    // Asked for by description. The connection composes the SQL, because the
    // quoting and paging syntax are engine specific and this is the interface.
    m_pageExecution = m_connection->browsePage(m_query);
    if (m_pageExecution == 0) {
        return;
    }
    // The count goes to the metadata session so a slow count(*) on a large
    // table does not hold up the page of rows the user is waiting to see.
    m_countExecution = m_connection->browseCount(m_query);

    m_status->setText(tr("Loading…"));
    updatePagingLabel();
}

void TableTab::onResultStarted(quint64 id, const QList<db::ColumnMeta>& columns) {
    if (id != m_pageExecution) {
        return;
    }
    m_model->beginResult(columns);
    refreshColumnChoices();
}

void TableTab::onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk) {
    if (id == m_countExecution) {
        // One row, one column: the total.
        bool ok = false;
        const long long total = chunk->value(0, 0).text.toLongLong(&ok);
        m_totalRows = ok ? total : -1;
        updatePagingLabel();
        return;
    }
    if (id != m_pageExecution) {
        return;
    }
    m_model->appendChunk(chunk);
    m_grid->fitColumnsOnce();
}

void TableTab::onResultFinished(quint64 id, const db::CommandSummary& summary) {
    if (id == m_countExecution) {
        m_countExecution = 0;
        return;
    }
    if (id != m_pageExecution) {
        return;
    }
    m_pageExecution = 0;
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
}

void TableTab::refreshColumnChoices() {
    const QString previous = m_filterColumn->currentText();
    m_filterColumn->clear();
    for (const db::ColumnMeta& column : m_model->columns()) {
        m_filterColumn->addItem(column.name);
    }
    const int index = m_filterColumn->findText(previous);
    if (index >= 0) {
        m_filterColumn->setCurrentIndex(index);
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

    QStringList active;
    active.reserve(m_query.filters.size());
    for (const db::ColumnFilter& filter : m_query.filters) {
        active.append(describe(filter));
    }
    m_activeFilters->setText(active.isEmpty() ? QString() : active.join(QStringLiteral("  ·  ")));
    m_activeFilters->setVisible(!active.isEmpty());
    m_filterClear->setEnabled(!m_query.filters.isEmpty());
}

void TableTab::applyTheme() {
    const Palette& palette = ThemeManager::shared().palette();
    const Typography& type = Typography::shared();

    setStyleSheet(QStringLiteral("QLabel#browseTitle { color: %1; font-family: \"%4\"; "
                                 "font-weight: 600; }"
                                 "QLabel#browsePaging { color: %2; font-family: \"%4\"; }"
                                 "QLabel#browseStatus { color: %2; background: %3; "
                                 "border-top: 1px solid %5; padding: 4px 10px; }"
                                 "QLabel#browseFilters { color: %6; background: %3; "
                                 "padding: 4px 10px; font-family: \"%4\"; }")
                      .arg(palette.foreground.name(),
                           palette.muted.name(),
                           palette.surface.name(),
                           type.monoFamily,
                           palette.border.name(),
                           palette.accent.name()));
    m_grid->applyTheme();
}

} // namespace bazashi::ui
