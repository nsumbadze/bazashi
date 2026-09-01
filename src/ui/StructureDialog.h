// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QHash>

#include "app/SchemaCatalog.h"

class QLabel;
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

private:
    void onRowsChunk(quint64 executionId, const db::ResultChunkPtr& chunk);
    void onResultFinished(quint64 executionId, const db::CommandSummary& summary);
    void rebuild();

    app::Connection& m_connection;
    QString m_schema;
    QString m_relation;

    quint64 m_columnExecution = 0;
    quint64 m_indexExecution = 0;
    quint64 m_constraintExecution = 0;
    QHash<quint64, QList<db::ResultChunkPtr>> m_chunks;

    QList<app::ColumnInfo> m_columns;
    QList<QStringList> m_indexes;
    QList<QStringList> m_constraints;
    int m_outstanding = 0;

    QTreeWidget* m_tree = nullptr;
    QLabel* m_status = nullptr;
};

} // namespace bazashi::ui
