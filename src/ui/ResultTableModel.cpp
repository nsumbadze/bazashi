// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ResultTableModel.h"

#include <QBrush>
#include <QFont>

#include <algorithm>
#include <functional>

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
    beginResetModel();
    m_chunks.clear();
    m_rowCount = 0;
    m_finished = false;
    m_summary = db::CommandSummary{};
    m_columns = std::move(columns);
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
    beginResetModel();
    m_chunks.clear();
    m_columns.clear();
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

    switch (role) {
    case Qt::DisplayRole:
    case Qt::EditRole: {
        // Decoded here, on demand, for visible cells only. A 200 000-row result
        // never has 200 000 strings alive.
        const db::CellValue value = chunk->value(localRow, index.column());
        if (value.isNull) {
            return role == Qt::DisplayRole ? nullPlaceholder() : QString();
        }
        return value.text;
    }

    case kIsNullRole:
        return chunk->isNull(localRow, index.column());

    case kInvalidEncodingRole:
        return chunk->value(localRow, index.column()).invalidEncoding;

    case Qt::FontRole: {
        if (!chunk->isNull(localRow, index.column())) {
            return {};
        }
        QFont font;
        font.setItalic(true);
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
    return {};
}

} // namespace bazashi::ui
