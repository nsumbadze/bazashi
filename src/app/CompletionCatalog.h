// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QObject>
#include <QStringList>

#include "db/api/ResultChunk.h"

namespace bazashi::app {

class Connection;

/// The names a query console can suggest, for one connection.
///
/// Read once per connection and kept, because the alternative -- a catalog
/// query per keystroke -- is a query per keystroke. Refreshed when the user
/// refreshes the schema, which is the same moment they would expect a new
/// table to start being offered.
///
/// A connection with four hundred tables costs one query and a few hundred
/// kilobytes. One with forty thousand would cost more than it is worth, so the
/// catalog stops at a bounded number of relations and says so rather than
/// quietly holding a hundred megabytes of names.
class CompletionCatalog : public QObject {
    Q_OBJECT

public:
    explicit CompletionCatalog(Connection& connection, QObject* parent = nullptr);

    /// Starts reading. Safe to call again; a second read while one is running
    /// is ignored rather than queued.
    void refresh();

    [[nodiscard]] bool isReady() const noexcept { return m_ready; }
    /// Qualified names, `schema.relation`, and the bare relation names too --
    /// people type `customer`, not `public.customer`.
    [[nodiscard]] const QStringList& relations() const noexcept { return m_relations; }
    /// Every column name in the database, deduplicated. What is offered when
    /// there is no qualifier to narrow it.
    [[nodiscard]] const QStringList& columns() const noexcept { return m_columns; }

    /// The columns of one relation, resolving an alias through `aliases` and a
    /// bare name through the schema search order. Empty when nothing matches,
    /// which is the honest answer for a typo.
    [[nodiscard]] QStringList columnsOf(const QString& qualifier,
                                        const QHash<QString, QString>& aliases) const;

    /// How many relations were read. Zero until the first read finishes.
    [[nodiscard]] int relationCount() const noexcept { return m_relationCount; }

    /// The ceiling above which the catalog stops collecting. Public so the
    /// interface can say why suggestions are incomplete rather than leaving
    /// the user to wonder.
    static constexpr int kMaxRelations = 20000;

    /// Fills the catalog directly, without a server.
    ///
    /// A test seam, and the reason one is justified: the interesting question
    /// about this class is what it costs at the size a real database reaches,
    /// and standing up four hundred tables over a connection to find out would
    /// measure PostgreSQL rather than the catalog.
    void populateForTesting(const QStringList& qualifiedRelations,
                            const QStringList& columnsPerRelation);

signals:
    void ready();

private:
    void onRowsChunk(quint64 executionId, const db::ResultChunkPtr& chunk);
    void onResultFinished(quint64 executionId, const db::CommandSummary& summary);

    Connection& m_connection;
    quint64 m_execution = 0;
    QList<db::ResultChunkPtr> m_chunks;

    bool m_ready = false;
    bool m_truncated = false;
    int m_relationCount = 0;
    QStringList m_relations;
    QStringList m_columns;
    /// Keyed by both `schema.relation` and the bare `relation`, so a lookup
    /// works whichever the user typed.
    QHash<QString, QStringList> m_columnsByRelation;
};

} // namespace bazashi::app
