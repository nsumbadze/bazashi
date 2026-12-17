// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QAbstractListModel>

#include "core/ScriptNotices.h"

namespace bazashi::ui {

/// A run's notices and warnings, one row per distinct message.
///
/// A delta becomes at most two model changes: the rows whose counts grew are
/// updated, and messages seen for the first time are inserted as one block at
/// the end. Rows never move, so the view keeps its scroll position.
class ScriptNoticeModel : public QAbstractListModel {
    Q_OBJECT

public:
    explicit ScriptNoticeModel(QObject* parent = nullptr);

    void merge(const core::ScriptNotices& delta);
    void clear();

    [[nodiscard]] const core::ScriptNotices& notices() const noexcept { return m_notices; }

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    /// The text comes from the server: the view draws it as plain text, and
    /// the tooltip -- which Qt reads as rich text -- is escaped.
    [[nodiscard]] QVariant data(const QModelIndex& index,
                                int role = Qt::DisplayRole) const override;

private:
    core::ScriptNotices m_notices;
};

} // namespace bazashi::ui
