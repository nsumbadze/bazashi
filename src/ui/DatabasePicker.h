// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QStringList>

#include "app/SchemaCatalog.h"

class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QTreeWidget;

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

/// Choose which databases on a server to open.
///
/// PostgreSQL cannot switch database on an open connection, so each one the
/// user picks becomes a connection of its own. The dialog says so rather than
/// implying a server is a single thing you connect to once.
class DatabasePicker : public QDialog {
    Q_OBJECT

public:
    explicit DatabasePicker(app::Connection& connection, QWidget* parent = nullptr);

    /// The databases the user ticked, excluding the one already open.
    [[nodiscard]] QStringList chosen() const;

    void applyTheme();

private:
    void onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk);
    void onResultFinished(quint64 id, const db::CommandSummary& summary);
    void rebuild();

    app::Connection& m_connection;
    quint64 m_execution = 0;
    QList<db::ResultChunkPtr> m_chunks;
    QList<app::DatabaseInfo> m_databases;

    QLineEdit* m_filter = nullptr;
    QTreeWidget* m_list = nullptr;
    QLabel* m_status = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
};

} // namespace bazashi::ui
