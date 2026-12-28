// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ResultTableModel.h"

#include <QBrush>
#include <QFont>
#include <QMap>

#include <algorithm>
#include <functional>

#include "ui/PlainText.h"

namespace bazashi::ui {
namespace {

/// What a NULL looks like in the grid. Rendered italic and dimmed as well, so
/// that a column genuinely containing the four characters "NULL" is not
/// indistinguishable from an absent value -- a distinction that matters more in
/// a database client than almost anywhere else.
const QString& nullPlaceholder() {
    static const QString placeholder = QStringLiteral("NULL");
    return placeholder;
}

} // namespace

ResultTableModel::ResultTableModel(QObject* parent)
    : QAbstractTableModel(parent) {}

void ResultTableModel::beginResult(QList<db::ColumnMeta> columns) {
    m_edits.clear();

    beginResetModel();
    m_chunks.clear();
    m_rowCount = 0;
    m_finished = false;
    m_summary = db::CommandSummary{};
    m_columns = std::move(columns);
    m_columnFacts.clear();
    endResetModel();
}

void ResultTableModel::appendChunk(db::ResultChunkPtr chunk) {
    if (!chunk || chunk->rowCount() == 0) {
        return;
    }

    const int added = chunk->rowCount();
    beginInsertRows(QModelIndex(), m_rowCount, m_rowCount + added - 1);
    m_chunks.push_back(ChunkEntry{.chunk = std::move(chunk), .firstRow = m_rowCount});
    m_rowCount += added;
    endInsertRows();
}

void ResultTableModel::endResult(db::CommandSummary summary) {
    m_summary = std::move(summary);
    m_finished = true;
}

void ResultTableModel::clear() {
    // An overlay of edits against rows that are about to be replaced would
    // point at whatever ends up in those positions next.
    m_edits.clear();

    beginResetModel();
    m_chunks.clear();
    m_columns.clear();
    m_columnFacts.clear();
    m_rowCount = 0;
    m_finished = false;
    m_summary = db::CommandSummary{};
    endResetModel();
}

int ResultTableModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : m_rowCount;
}

int ResultTableModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_columns.size());
}

const db::ResultChunk* ResultTableModel::locate(int row, int* localRow) const {
    if (row < 0 || row >= m_rowCount || m_chunks.empty()) {
        return nullptr;
    }

    // Binary search over chunk start rows. Linear scanning would be fine for
    // ten chunks and quadratic for the hundred a large result produces, which
    // is exactly when it matters.
    const auto it = std::ranges::upper_bound(m_chunks, row, std::less<>{}, &ChunkEntry::firstRow);

    const auto entry = std::prev(it);
    if (localRow != nullptr) {
        *localRow = row - entry->firstRow;
    }
    return entry->chunk.get();
}

QList<db::ResultChunkPtr> ResultTableModel::chunks() const {
    QList<db::ResultChunkPtr> pointers;
    pointers.reserve(static_cast<qsizetype>(m_chunks.size()));
    for (const ChunkEntry& entry : m_chunks) {
        pointers.append(entry.chunk);
    }
    return pointers;
}

const db::ResultChunk* ResultTableModel::chunkForRow(int row) const {
    return locate(row, nullptr);
}

QVariant ResultTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid()) {
        return {};
    }

    int localRow = 0;
    const db::ResultChunk* chunk = locate(index.row(), &localRow);
    if (chunk == nullptr) {
        return {};
    }

    const PendingEdit* pending = editAt(index.row(), index.column());

    switch (role) {
    case Qt::DisplayRole:
    case Qt::EditRole: {
        // A pending edit is shown in place of what was read, so the grid shows
        // what will be saved rather than what is on the server.
        if (pending != nullptr) {
            if (!pending->value.has_value()) {
                return role == Qt::DisplayRole ? nullPlaceholder() : QString();
            }
            return *pending->value;
        }
        // Decoded here, on demand, for visible cells only. A 200 000-row result
        // never has 200 000 strings alive.
        const db::CellValue value = chunk->value(localRow, index.column());
        if (value.isNull) {
            return role == Qt::DisplayRole ? nullPlaceholder() : QString();
        }
        return value.text;
    }

    case kIsDirtyRole:
        return pending != nullptr;

    case kIsNullRole:
        if (pending != nullptr) {
            return !pending->value.has_value();
        }
        return chunk->isNull(localRow, index.column());

    case kInvalidEncodingRole:
        return chunk->value(localRow, index.column()).invalidEncoding;

    case Qt::FontRole: {
        const bool isNull = pending != nullptr ? !pending->value.has_value()
                                               : chunk->isNull(localRow, index.column());
        if (!isNull && pending == nullptr) {
            return {};
        }
        QFont font;
        font.setItalic(isNull);
        // An unsaved cell is bold: the grid is showing something the server
        // has not been told about, and that difference has to be visible.
        font.setBold(pending != nullptr);
        return font;
    }

    case Qt::ToolTipRole: {
        const db::CellValue value = chunk->value(localRow, index.column());
        if (value.invalidEncoding) {
            return QStringLiteral("This value is not valid UTF-8 and is shown with "
                                  "replacement characters.");
        }
        if (value.isNull) {
            return QStringLiteral("SQL NULL (no value), not the text \"NULL\".");
        }
        return {};
    }

    case Qt::TextAlignmentRole:
        return {static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter)};

    default:
        return {};
    }
}

const ResultTableModel::PendingEdit* ResultTableModel::editAt(int row, int column) const {
    if (m_edits.isEmpty()) {
        return nullptr;
    }
    const auto it = m_edits.constFind((static_cast<qint64>(row) * m_columns.size()) + column);
    return it == m_edits.constEnd() ? nullptr : &*it;
}

void ResultTableModel::setEditable(bool editable, const QStringList& identityColumns) {
    // Editable only with an identity. Without one, a change cannot name a
    // single row -- see db/pg/PgRowEdit.
    m_editable = editable && !identityColumns.isEmpty();
    m_identityColumns = identityColumns;
    discardEdits();
}

Qt::ItemFlags ResultTableModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags base = QAbstractTableModel::flags(index);
    if (!m_editable || !index.isValid()) {
        return base;
    }
    return base | Qt::ItemIsEditable;
}

bool ResultTableModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!m_editable || role != Qt::EditRole || !index.isValid()) {
        return false;
    }

    int localRow = 0;
    const db::ResultChunk* chunk = locate(index.row(), &localRow);
    if (chunk == nullptr) {
        return false;
    }

    const db::CellValue original = chunk->value(localRow, index.column());
    const QString edited = value.toString();
    const qint64 key = (static_cast<qint64>(index.row()) * m_columns.size()) + index.column();

    // Typing the value back that was already there is not an edit. Without
    // this, clicking into a cell and pressing Enter queues a change that
    // updates a row to what it already says.
    if (!original.isNull && original.text == edited) {
        if (m_edits.remove(key) > 0) {
            emit dataChanged(index, index);
            emit pendingChangesChanged(pendingCount());
        }
        return true;
    }

    m_edits.insert(key, PendingEdit{.row = index.row(), .column = index.column(), .value = edited});
    emit dataChanged(index, index);
    emit pendingChangesChanged(pendingCount());
    return true;
}

void ResultTableModel::discardEdits() {
    if (m_edits.isEmpty()) {
        return;
    }
    m_edits.clear();
    if (rowCount() > 0 && columnCount() > 0) {
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    }
    emit pendingChangesChanged(0);
}

db::ChangeSet ResultTableModel::pendingChanges(const QString& schema,
                                               const QString& relation) const {
    db::ChangeSet set;
    set.schema = schema;
    set.relation = relation;
    if (m_edits.isEmpty()) {
        return set;
    }

    // Grouped by row: several cells edited in one row are one UPDATE, not one
    // per cell. Ordered by row so the generated SQL reads in the order the
    // user sees.
    QMap<int, QList<PendingEdit>> byRow;
    for (const PendingEdit& edit : m_edits) {
        byRow[edit.row].append(edit);
    }

    for (auto it = byRow.constBegin(); it != byRow.constEnd(); ++it) {
        int localRow = 0;
        const db::ResultChunk* chunk = locate(it.key(), &localRow);
        if (chunk == nullptr) {
            continue;
        }

        db::RowChange change;
        change.kind = db::RowChangeKind::Update;

        // The identity comes from the chunk, never from the overlay: editing a
        // key column must still address the row it was read from, or the
        // update goes looking for the row it is about to create.
        for (const QString& column : m_identityColumns) {
            int columnIndex = -1;
            for (int i = 0; i < m_columns.size(); ++i) {
                if (m_columns.at(i).name == column) {
                    columnIndex = i;
                    break;
                }
            }
            if (columnIndex < 0) {
                // A key column that is not in the result: the user selected a
                // subset of columns. Without it the row cannot be addressed,
                // so the change is dropped rather than sent unqualified.
                change.identity.clear();
                break;
            }
            const db::CellValue value = chunk->value(localRow, columnIndex);
            change.identity.append(
                db::CellValueEdit{.column = column,
                                  .value = value.isNull ? std::optional<QString>()
                                                        : std::optional<QString>(value.text)});
        }
        if (change.identity.isEmpty()) {
            continue;
        }

        for (const PendingEdit& edit : it.value()) {
            if (edit.column >= m_columns.size()) {
                continue;
            }
            change.values.append(
                db::CellValueEdit{.column = m_columns.at(edit.column).name, .value = edit.value});
        }
        if (!change.values.isEmpty()) {
            set.changes.append(change);
        }
    }
    return set;
}

QVariant ResultTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation == Qt::Vertical) {
        return role == Qt::DisplayRole ? QVariant(section + 1) : QVariant();
    }

    if (section < 0 || section >= m_columns.size()) {
        return {};
    }

    if (role == Qt::DisplayRole) {
        return {m_columns.at(section).name};
    }
    if (section >= m_columnFacts.size()) {
        return {};
    }
    const app::ColumnFacts& facts = m_columnFacts.at(section);
    switch (role) {
    case kColumnTypeRole:
        return facts.type.isEmpty() ? QVariant() : QVariant(facts.type);
    case kColumnKeyRole:
        return static_cast<int>(facts.key.mark());
    case Qt::ToolTipRole: {
        // Type and table names come from the server, and a tooltip is rich
        // text whenever the string looks like it might be.
        const QString description = app::describeColumn(facts);
        return description.isEmpty() ? QVariant() : QVariant(escapeForTooltip(description));
    }
    default:
        return {};
    }
}

void ResultTableModel::setColumnFacts(QList<app::ColumnFacts> facts) {
    // One per column or none: facts for another result's columns would put
    // one table's keys on another table's headers.
    if (facts.size() != m_columns.size()) {
        facts.clear();
    }
    if (facts == m_columnFacts) {
        return;
    }
    m_columnFacts = std::move(facts);
    if (!m_columns.isEmpty()) {
        emit headerDataChanged(Qt::Horizontal, 0, static_cast<int>(m_columns.size()) - 1);
    }
}

} // namespace bazashi::ui
