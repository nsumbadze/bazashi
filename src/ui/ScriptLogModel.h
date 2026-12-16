// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractListModel>

#include <deque>

#include "core/ScriptLog.h"

namespace bazashi::ui {

/// The run log, one collapsed entry per row.
///
/// Fed the deltas a run reports ten times a second. Each delta becomes at most
/// three model changes -- the last row grows, new rows are inserted as one
/// block, the oldest are removed as one block past the cap -- so the view keeps
/// its scroll position and selection, which a reset per delta would throw away.
class ScriptLogModel : public QAbstractListModel {
    Q_OBJECT

public:
    static constexpr std::size_t kMaxRows = core::ScriptLog::kMaxEntries;

    explicit ScriptLogModel(QObject* parent = nullptr);

    void merge(const core::ScriptLog& delta);
    void clear();

    [[nodiscard]] const std::deque<core::ScriptLogEntry>& entries() const noexcept {
        return m_entries;
    }
    /// Entries no longer shown, dropped by this model or before reaching it.
    [[nodiscard]] qint64 droppedEntries() const noexcept { return m_dropped; }

    /// "1–6 · INSERT ×6 · 6 rows": what the view shows, and what a saved log
    /// says.
    [[nodiscard]] static QString lineFor(const core::ScriptLogEntry& entry);

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index,
                                int role = Qt::DisplayRole) const override;

private:
    std::deque<core::ScriptLogEntry> m_entries;
    qint64 m_dropped = 0;
};

} // namespace bazashi::ui
