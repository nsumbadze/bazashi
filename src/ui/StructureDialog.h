// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QHash>

#include "app/SchemaCatalog.h"

class QLabel;
class QPushButton;
class QTreeWidget;

namespace bazashi::app {
class Connection;
}

namespace bazashi::ui {

/// What a table is actually made of: columns, indexes and constraints.
///
/// The tree shows column names and types; this shows the rest, which is where
/// the answers live when a write is rejected or a query is slow. A CHECK
/// nobody can see is a rejected INSERT with no explanation, and an index
/// nobody can see is a sequential scan nobody can account for.
///
/// Definitions come from the server's own `pg_get_indexdef` and
/// `pg_get_constraintdef` rather than being reassembled here: expression
/// indexes, partial indexes and operator classes are exactly where a
/// hand-rolled version starts describing something that is not there.
///
/// Copy DDL puts the relation's CREATE script on the clipboard. It is read
/// with the rest, in one statement of its own, so the button is ready by the
/// time the view is -- and stays disabled, saying why, for a relation the
/// script cannot describe.
class StructureDialog : public QDialog {
    Q_OBJECT

public:
    StructureDialog(app::Connection& connection,
                    QString schema,
                    QString relation,
                    QWidget* parent = nullptr);

    /// The section headings and their row counts, for tests.
    [[nodiscard]] QStringList sectionsForTesting() const;
    /// Every row as "section | name | kind", for tests. Counts differ between
    /// server versions -- PostgreSQL 17 started reporting NOT NULL in
    /// pg_constraint -- so what is worth asserting is which kinds are there.
    [[nodiscard]] QStringList rowsForTesting() const;

    [[nodiscard]] QPushButton* copyDdlButton() const { return m_copyDdl; }
    /// The line under the tree: "Copied DDL for …", or why there is none.
    [[nodiscard]] QString statusText() const;

    /// What Copy DDL puts on the clipboard, for the status line and the window.
    [[nodiscard]] static QString copiedMessage(const QString& schema, const QString& relation);

private:
    void onRowsChunk(quint64 executionId, const db::ResultChunkPtr& chunk);
    void onResultFinished(quint64 executionId, const db::CommandSummary& summary);
    void rebuild();
    void copyDdl();
    void updateStatus();

    app::Connection& m_connection;
    QString m_schema;
    QString m_relation;

    quint64 m_columnExecution = 0;
    quint64 m_indexExecution = 0;
    quint64 m_constraintExecution = 0;
    quint64 m_definitionExecution = 0;
    QHash<quint64, QList<db::ResultChunkPtr>> m_chunks;

    QList<app::ColumnInfo> m_columns;
    QList<QStringList> m_indexes;
    QList<QStringList> m_constraints;
    int m_outstanding = 0;
    bool m_built = false;

    core::sql::DdlScript m_ddl;
    /// Said under the tree once the view is built: the copy, or why not.
    QString m_note;

    QTreeWidget* m_tree = nullptr;
    QLabel* m_status = nullptr;
    QPushButton* m_copyDdl = nullptr;
};

} // namespace bazashi::ui
