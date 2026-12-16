// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ScriptLogModel.h"

#include <QLocale>

#include <algorithm>

namespace bazashi::ui {

ScriptLogModel::ScriptLogModel(QObject* parent)
    : QAbstractListModel(parent) {}

void ScriptLogModel::merge(const core::ScriptLog& delta) {
    m_dropped += delta.droppedEntries();
    const std::deque<core::ScriptLogEntry>& incoming = delta.entries();
    if (incoming.empty()) {
        return;
    }

    auto next = incoming.cbegin();
    // The first new entry continues the last row when it is the same command:
    // the I/O thread's tick does not get to split "INSERT ×4,210" in two.
    if (!m_entries.empty() && m_entries.back().verb == next->verb) {
        core::ScriptLogEntry& last = m_entries.back();
        last.statements += next->statements;
        if (next->rows >= 0) {
            last.rows = std::max<qint64>(last.rows, 0) + next->rows;
        }
        last.lastLine = next->lastLine;
        const QModelIndex changed = index(static_cast<int>(m_entries.size()) - 1);
        emit dataChanged(changed, changed, {Qt::DisplayRole});
        ++next;
    }

    const auto adding = static_cast<std::size_t>(std::distance(next, incoming.cend()));
    if (adding == 0) {
        return;
    }
    // Only the newest kMaxRows of what is being added could survive at all.
    if (adding > kMaxRows) {
        m_dropped += static_cast<qint64>(adding - kMaxRows);
        next += static_cast<std::ptrdiff_t>(adding - kMaxRows);
    }
    const std::size_t kept = std::min(adding, kMaxRows);

    const std::size_t overflow =
        m_entries.size() + kept > kMaxRows ? m_entries.size() + kept - kMaxRows : 0;
    if (overflow > 0) {
        beginRemoveRows(QModelIndex(), 0, static_cast<int>(overflow) - 1);
        m_entries.erase(m_entries.begin(),
                        m_entries.begin() + static_cast<std::ptrdiff_t>(overflow));
        m_dropped += static_cast<qint64>(overflow);
        endRemoveRows();
    }

    const int first = static_cast<int>(m_entries.size());
    beginInsertRows(QModelIndex(), first, first + static_cast<int>(kept) - 1);
    m_entries.insert(m_entries.end(), next, incoming.cend());
    endInsertRows();
}

void ScriptLogModel::clear() {
    beginResetModel();
    m_entries.clear();
    m_dropped = 0;
    endResetModel();
}

QString ScriptLogModel::lineFor(const core::ScriptLogEntry& entry) {
    const QLocale locale;
    const QString lines = entry.firstLine == entry.lastLine
                              ? locale.toString(entry.firstLine)
                              : QStringLiteral("%1–%2").arg(locale.toString(entry.firstLine),
                                                            locale.toString(entry.lastLine));
    return QStringLiteral("%1 · %2").arg(lines, core::ScriptLog::describe(entry, locale));
}

int ScriptLogModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

QVariant ScriptLogModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= m_entries.size()) {
        return {};
    }
    if (role == Qt::DisplayRole) {
        return lineFor(m_entries.at(static_cast<std::size_t>(index.row())));
    }
    return {};
}

} // namespace bazashi::ui
