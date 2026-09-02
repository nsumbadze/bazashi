// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/CompletionCatalog.h"

#include <QSet>

#include "app/Connection.h"

namespace bazashi::app {

CompletionCatalog::CompletionCatalog(Connection& connection, QObject* parent)
    : QObject(parent),
      m_connection(connection) {
    connect(&m_connection, &Connection::rowsChunk, this, &CompletionCatalog::onRowsChunk);
    connect(&m_connection, &Connection::resultFinished, this, &CompletionCatalog::onResultFinished);
}

void CompletionCatalog::refresh() {
    if (m_execution != 0 || !m_connection.isOpen()) {
        return;
    }
    m_chunks.clear();
    m_execution = m_connection.requestCompletionCatalog();
}

void CompletionCatalog::onRowsChunk(quint64 executionId, const db::ResultChunkPtr& chunk) {
    if (executionId == m_execution) {
        m_chunks.append(chunk);
    }
}

void CompletionCatalog::onResultFinished(quint64 executionId, const db::CommandSummary& summary) {
    if (executionId != m_execution) {
        return;
    }
    m_execution = 0;

    if (summary.error.isError()) {
        // Suggestions are a convenience. A failure here costs the user the
        // list, not the session, so it is not reported as an error -- but the
        // catalog stays unready rather than pretending to be complete.
        m_chunks.clear();
        return;
    }

    m_relations.clear();
    m_columns.clear();
    m_columnsByRelation.clear();
    m_truncated = false;
    m_relationCount = 0;

    QSet<QString> seenColumns;
    /// Bare relation name to the qualified one that owns it. Two schemas can
    /// hold a `users`, and the bare name has to mean one of them -- appending
    /// from both would offer `users.` the union of their columns, which is a
    /// set that exists in no single table. First in nspname order wins, which
    /// is at least deterministic.
    QHash<QString, QString> bareOwner;
    QString currentRelation;

    for (const db::ResultChunkPtr& chunk : m_chunks) {
        for (int row = 0; row < chunk->rowCount(); ++row) {
            const QString schema = chunk->value(row, 0).text;
            const QString relation = chunk->value(row, 1).text;
            const db::CellValue column = chunk->value(row, 2);

            const QString qualified = QStringLiteral("%1.%2").arg(schema, relation);
            if (qualified != currentRelation) {
                if (m_relationCount >= kMaxRelations) {
                    // A database this size would cost more memory than the
                    // feature is worth. Stopping is visible in relationCount();
                    // silently holding it all is not.
                    m_truncated = true;
                    break;
                }
                currentRelation = qualified;
                ++m_relationCount;
                m_relations.append(qualified);
                m_columnsByRelation.insert(qualified, {});

                // Also bare: people type `customer`, not `public.customer`.
                // Through a hash rather than QStringList::contains, which was
                // a linear scan inside a loop over every relation -- fine for
                // the twenty tables it was written against, and hundreds of
                // millions of comparisons on a database at the ceiling.
                if (!bareOwner.contains(relation)) {
                    bareOwner.insert(relation, qualified);
                    m_relations.append(relation);
                    m_columnsByRelation.insert(relation, {});
                }
            }

            // A relation with no columns still exists -- an empty view, a
            // table someone is midway through creating -- and the LEFT JOIN
            // gives it one row with a NULL column name.
            if (column.isNull || column.text.isEmpty()) {
                continue;
            }
            m_columnsByRelation[qualified].append(column.text);
            if (bareOwner.value(relation) == qualified) {
                m_columnsByRelation[relation].append(column.text);
            }
            if (!seenColumns.contains(column.text)) {
                seenColumns.insert(column.text);
                m_columns.append(column.text);
            }
        }
        if (m_truncated) {
            break;
        }
    }

    m_chunks.clear();
    m_ready = true;
    emit ready();
}

void CompletionCatalog::populateForTesting(const QStringList& qualifiedRelations,
                                           const QStringList& columnsPerRelation) {
    m_relations.clear();
    m_columns.clear();
    m_columnsByRelation.clear();
    m_relationCount = 0;

    QSet<QString> seenColumns;
    for (const QString& qualified : qualifiedRelations) {
        const QString bare = qualified.section(QLatin1Char('.'), -1);
        ++m_relationCount;
        m_relations.append(qualified);
        m_columnsByRelation.insert(qualified, columnsPerRelation);
        if (!m_columnsByRelation.contains(bare)) {
            m_relations.append(bare);
            m_columnsByRelation.insert(bare, columnsPerRelation);
        }
        for (const QString& column : columnsPerRelation) {
            if (!seenColumns.contains(column)) {
                seenColumns.insert(column);
                m_columns.append(column);
            }
        }
    }
    m_ready = true;
    emit ready();
}

QStringList CompletionCatalog::columnsOf(const QString& qualifier,
                                         const QHash<QString, QString>& aliases) const {
    // The alias first: in `FROM app.customer c`, `c` is the customer table for
    // the length of this statement, whatever else `c` might name elsewhere.
    const QString resolved = aliases.value(qualifier, qualifier);
    if (const auto found = m_columnsByRelation.constFind(resolved);
        found != m_columnsByRelation.constEnd()) {
        return *found;
    }

    // A schema name rather than a relation: `app.` offers the relations in it.
    QStringList inSchema;
    const QString prefix = resolved + QLatin1Char('.');
    for (const QString& relation : m_relations) {
        if (relation.startsWith(prefix)) {
            inSchema.append(relation.mid(prefix.size()));
        }
    }
    return inSchema;
}

} // namespace bazashi::app
