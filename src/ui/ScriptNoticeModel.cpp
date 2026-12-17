// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ScriptNoticeModel.h"

#include <QFont>

#include "ui/PlainText.h"

namespace bazashi::ui {

ScriptNoticeModel::ScriptNoticeModel(QObject* parent)
    : QAbstractListModel(parent) {}

void ScriptNoticeModel::merge(const core::ScriptNotices& delta) {
    if (delta.isEmpty()) {
        return;
    }
    const int before = rowCount();
    const auto adding = static_cast<int>(m_notices.newEntriesIn(delta));
    if (adding > 0) {
        beginInsertRows(QModelIndex(), before, before + adding - 1);
    }
    m_notices.merge(delta);
    if (adding > 0) {
        endInsertRows();
    }
    // Counts and line ranges of rows already shown may have grown. Telling the
    // view about all of them is one signal; finding which would cost more.
    if (before > 0) {
        emit dataChanged(index(0), index(before - 1), {Qt::DisplayRole, Qt::ToolTipRole});
    }
}

void ScriptNoticeModel::clear() {
    beginResetModel();
    m_notices = {};
    endResetModel();
}

int ScriptNoticeModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_notices.entries().size());
}

QVariant ScriptNoticeModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) {
        return {};
    }
    const core::ScriptNotice& notice =
        m_notices.entries().at(static_cast<std::size_t>(index.row()));
    switch (role) {
    case Qt::DisplayRole:
        return core::ScriptNotices::describe(notice);
    case Qt::ToolTipRole:
        return escapeForTooltip(notice.message);
    case Qt::FontRole:
        if (core::ScriptNotices::isWarning(notice.severity)) {
            QFont bold;
            bold.setBold(true);
            return bold;
        }
        return {};
    default:
        return {};
    }
}

} // namespace bazashi::ui
