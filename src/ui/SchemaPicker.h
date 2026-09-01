// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QStringList>

#include "app/SchemaCatalog.h"

class QCheckBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QTreeWidget;

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

/// Choose which of a server's schemas the sidebar lists.
///
/// A production server can have hundreds, and a tree that lists all of them is
/// a tree nobody scrolls. The choice belongs to the connection rather than to
/// the window: it is a fact about that server, and it should survive a restart
/// the way the connection's name does.
///
/// Ticking nothing means "all of them" rather than "none". A dialog that can
/// leave the sidebar empty is one that will, and the empty result looks
/// exactly like a broken connection.
class SchemaPicker : public QDialog {
    Q_OBJECT

public:
    explicit SchemaPicker(app::Connection& connection, QWidget* parent = nullptr);

    /// The schemas the user ticked. Empty means every one of them.
    [[nodiscard]] QStringList chosen() const;
    [[nodiscard]] bool showSystemSchemas() const;

private:
    void onRowsChunk(quint64 id, const db::ResultChunkPtr& chunk);
    void onResultFinished(quint64 id, const db::CommandSummary& summary);
    void rebuild();
    void updateSummary();

    app::Connection& m_connection;
    quint64 m_execution = 0;
    QList<db::ResultChunkPtr> m_chunks;
    QList<app::SchemaInfo> m_schemas;
    /// Ticks survive filtering: typing in the filter box must not silently
    /// clear a choice made three keystrokes ago.
    QStringList m_ticked;

    QLineEdit* m_filter = nullptr;
    QTreeWidget* m_list = nullptr;
    QCheckBox* m_showSystem = nullptr;
    QLabel* m_status = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
    bool m_rebuilding = false;
};

} // namespace bazashi::ui
