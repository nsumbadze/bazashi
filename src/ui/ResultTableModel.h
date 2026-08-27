// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractTableModel>
#include <QList>

#include <vector>

#include "db/api/ResultChunk.h"

namespace bazashi::ui {

/// Accumulates streamed result chunks for display.
///
/// This is the GUI-thread half of the ownership split in docs/adr/0006. The
/// session builds an immutable chunk on a database I/O thread, seals it, and
/// emits one shared_ptr; this model appends that pointer to a vector and tells
/// the view. The row data is never copied a second time, and every mutation of
/// the model happens on the model's own thread, which Qt requires.
///
/// Row lookup is a binary search over a prefix-sum index rather than a direct
/// index, which is the price of not concatenating the chunks.
class ResultTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    /// True when the underlying cell is SQL NULL, so a delegate can render it
    /// differently from the string "NULL".
    static constexpr int kIsNullRole = Qt::UserRole + 1;
    /// True when the cell's bytes were not valid UTF-8.
    static constexpr int kInvalidEncodingRole = Qt::UserRole + 2;

    explicit ResultTableModel(QObject* parent = nullptr);

    /// Starts a new result. Clears whatever was there.
    void beginResult(QList<db::ColumnMeta> columns);
    void appendChunk(db::ResultChunkPtr chunk);
    void endResult(db::CommandSummary summary);
    void clear();

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant
    headerData(int section, Qt::Orientation orientation, int role) const override;

    [[nodiscard]] bool isFinished() const noexcept { return m_finished; }
    [[nodiscard]] const db::CommandSummary& summary() const noexcept { return m_summary; }
    [[nodiscard]] const QList<db::ColumnMeta>& columns() const noexcept { return m_columns; }
    [[nodiscard]] int chunkCount() const noexcept { return static_cast<int>(m_chunks.size()); }

    /// The chunk backing a row, for tests that need to prove no copy happened.
    [[nodiscard]] const db::ResultChunk* chunkForRow(int row) const;

private:
    struct ChunkEntry {
        db::ResultChunkPtr chunk;
        int firstRow = 0;
    };

    [[nodiscard]] const db::ResultChunk* locate(int row, int* localRow) const;

    std::vector<ChunkEntry> m_chunks;
    QList<db::ColumnMeta> m_columns;
    db::CommandSummary m_summary;
    int m_rowCount = 0;
    bool m_finished = false;
};

} // namespace bazashi::ui
