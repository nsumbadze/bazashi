// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractTableModel>
#include <QHash>
#include <QList>
#include <QStringList>

#include <optional>
#include <vector>

#include "app/ColumnFacts.h"
#include "db/api/ResultChunk.h"
#include "db/api/RowEdit.h"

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
    /// True when the cell holds an unsaved edit.
    static constexpr int kIsDirtyRole = Qt::UserRole + 3;
    /// Header roles. The column's type as the server names it, e.g.
    /// "timestamp with time zone"; invalid while it is not known.
    static constexpr int kColumnTypeRole = Qt::UserRole + 4;
    /// The key mark the header shows, as an int of app::KeyMark.
    static constexpr int kColumnKeyRole = Qt::UserRole + 5;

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

    /// What the headers say besides each column's name: its type and its keys.
    ///
    /// Set after the result has started, whenever the catalog answers, and
    /// cleared by the next beginResult(). Only the header roles read it: the
    /// display role stays the bare name, so a copy with headers and every
    /// export still write the column's name and nothing else.
    void setColumnFacts(QList<app::ColumnFacts> facts);
    [[nodiscard]] const QList<app::ColumnFacts>& columnFacts() const noexcept {
        return m_columnFacts;
    }

    /// The chunk backing a row, for tests that need to prove no copy happened.
    [[nodiscard]] const db::ResultChunk* chunkForRow(int row) const;

    /// The chunks, in order, for streaming the result somewhere else.
    ///
    /// Handed out as pointers rather than copied: an export of a large result
    /// that first duplicates every row defeats the point of never copying them
    /// in the first place. Shared pointers, because the Pretty export holds
    /// them until it has seen the last row.
    [[nodiscard]] QList<db::ResultChunkPtr> chunks() const;

    // --- editing -----------------------------------------------------------
    //
    // Edits are an *overlay*, never a mutation of a chunk. The chunks are
    // immutable, shared by pointer across a thread boundary, and the whole
    // no-copy story in ADR-0006 rests on their staying that way. A pending
    // edit is a value remembered beside the row, consulted on the way out.

    /// Makes cells editable. `identityColumns` are the primary-key columns
    /// used to address a row; editing is refused without them, because a
    /// change that cannot name one row can change any number of them.
    void setEditable(bool editable, const QStringList& identityColumns);
    [[nodiscard]] bool isEditable() const noexcept { return m_editable; }

    /// The queued changes, ready for db::pg::planEdits. Row identities are
    /// taken from the values as **read**, not as edited: editing a key column
    /// must still address the row it came from.
    [[nodiscard]] db::ChangeSet pendingChanges(const QString& schema,
                                               const QString& relation) const;
    [[nodiscard]] int pendingCount() const noexcept { return static_cast<int>(m_edits.size()); }
    void discardEdits();

    [[nodiscard]] Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

signals:
    void pendingChangesChanged(int count);

private:
    /// One pending cell edit. `std::nullopt` is SQL NULL.
    struct PendingEdit {
        int row = 0;
        int column = 0;
        std::optional<QString> value;
    };

    [[nodiscard]] const PendingEdit* editAt(int row, int column) const;

    struct ChunkEntry {
        db::ResultChunkPtr chunk;
        int firstRow = 0;
    };

    bool m_editable = false;
    QStringList m_identityColumns;
    /// Keyed by row * columnCount + column, so lookup on every painted cell is
    /// a hash probe rather than a scan of every edit.
    QHash<qint64, PendingEdit> m_edits;

    [[nodiscard]] const db::ResultChunk* locate(int row, int* localRow) const;

    std::vector<ChunkEntry> m_chunks;
    QList<db::ColumnMeta> m_columns;
    QList<app::ColumnFacts> m_columnFacts;
    db::CommandSummary m_summary;
    int m_rowCount = 0;
    bool m_finished = false;
};

} // namespace bazashi::ui
