// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>

#include <optional>

#include "db/api/ConnectionConfig.h"
#include "db/api/ResultExport.h"
#include "db/api/TableQuery.h"

class QStatusBar;
class QTabWidget;
class QWidget;

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

class ResultTableModel;
class TableTab;

/// Moving data in and out: export, import, dump, restore, structure.
///
/// Pulled out of MainWindow, which was two thousand lines by holding this
/// alongside tabs, commands, the workspace and the connection lifecycle. These
/// five belong together -- each starts from "the relation or result the user is
/// pointing at" and ends in a file or a dialog -- and none of them needs to
/// know anything else about the window.
///
/// It asks the window for the thing in front and for a place to report
/// progress, and does the rest itself.
class DataActions : public QObject {
    Q_OBJECT

public:
    DataActions(QTabWidget& tabs, QStatusBar& statusBar, QWidget& parent);

    /// The result model of whichever tab is in front, of either kind.
    [[nodiscard]] ResultTableModel* currentResultModel() const;
    /// The relation being acted on: the browse tab in front, else the caller's
    /// fallback -- which the window fills from the sidebar selection.
    [[nodiscard]] db::TableQuery relationInFront(const db::TableQuery& fallback) const;

    void exportResult();
    /// Every result of the SQL file run in front, one file each, into a
    /// folder the user picks -- or all of them onto the clipboard.
    void exportAllResults();
    void importInto(app::Connection& connection, const db::TableQuery& target);
    void showStructure(app::Connection& connection, const db::TableQuery& target);
    /// Puts the relation's CREATE script on the clipboard, without opening
    /// the structure view, and says so in the status bar -- or says why not.
    void copyDdl(app::Connection& connection, const db::TableQuery& target);
    void dump(app::Connection& connection);
    void restore(app::Connection& connection);
    /// Where pg_dump and psql should connect for `connection`: wherever its own
    /// sessions do. Empty for a tunnelled connection that is not open, which
    /// has no tunnel to go through -- the saved address is only meaningful from
    /// the far side of it.
    [[nodiscard]] static std::optional<db::ConnectionConfig>
    toolTarget(const app::Connection& connection);

signals:
    /// An import finished, so anything showing that connection is stale.
    void relationsChanged(app::Connection* connection);

private:
    void exportWholeTable(TableTab& tab, const QString& path, const db::ExportOptions& options);
    /// Every result of the tab in front on the clipboard at once, in the order
    /// their files would be written, each under the name its file would get.
    void copyAllResults(QWidget& front, const db::ExportOptions& options);
    /// The password held in memory for a connection, if any. Only that: the
    /// keyring is read asynchronously, and blocking on a locked one here would
    /// freeze the interface at the worst moment.
    [[nodiscard]] static QString passwordFor(const app::Connection& connection);

    QTabWidget& m_tabs;
    QStatusBar& m_statusBar;
    QWidget& m_parent;
};

} // namespace bazashi::ui
