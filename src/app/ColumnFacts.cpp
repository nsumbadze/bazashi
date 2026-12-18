// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/ColumnFacts.h"

#include <QMap>

namespace bazashi::app {
namespace {

/// Every row of a result, in order, regardless of how it was chunked.
template<typename Visit>
void forEachRow(const QList<db::ResultChunkPtr>& chunks, Visit visit) {
    for (const db::ResultChunkPtr& chunk : chunks) {
        if (!chunk) {
            continue;
        }
        for (int row = 0; row < chunk->rowCount(); ++row) {
            visit(*chunk, row);
        }
    }
}

QString text(const db::ResultChunk& chunk, int row, int column) {
    return chunk.value(row, column).text;
}

void appendUnique(QStringList& list, const QString& value) {
    if (!list.contains(value)) {
        list.append(value);
    }
}

QString reference(const QString& schema, const QString& relation, const QStringList& columns) {
    const QString table = schema.isEmpty() ? relation : schema + QLatin1Char('.') + relation;
    return table + QLatin1Char('(') + columns.join(QStringLiteral(", ")) + QLatin1Char(')');
}

} // namespace

KeyMark ColumnKey::mark() const noexcept {
    if (primary) {
        return KeyMark::Primary;
    }
    if (isForeign()) {
        return KeyMark::Foreign;
    }
    if (unique) {
        return KeyMark::Unique;
    }
    return KeyMark::None;
}

QString describeColumn(const ColumnFacts& facts) {
    QStringList parts;
    if (!facts.type.isEmpty()) {
        parts.append(facts.type);
    }
    if (facts.key.primary) {
        parts.append(QStringLiteral("primary key"));
    }
    for (const QString& target : facts.key.references) {
        parts.append(QStringLiteral("foreign key \u2192 ") + target);
    }
    if (facts.key.unique) {
        parts.append(QStringLiteral("unique"));
    }
    return parts.join(QStringLiteral(" \u00b7 "));
}

QHash<TypeRef, QString> parseResultTypes(const QList<db::ResultChunkPtr>& chunks) {
    QHash<TypeRef, QString> types;
    forEachRow(chunks, [&](const db::ResultChunk& chunk, int row) {
        bool oidOk = false;
        bool modifierOk = false;
        const unsigned int oid = text(chunk, row, 0).toUInt(&oidOk);
        const int modifier = text(chunk, row, 1).toInt(&modifierOk);
        const QString name = text(chunk, row, 2);
        if (oidOk && modifierOk && !name.isEmpty()) {
            types.insert(TypeRef{.oid = oid, .modifier = modifier}, name);
        }
    });
    return types;
}

QHash<unsigned int, TableKeys> parseResultKeys(const QList<db::ResultChunkPtr>& chunks) {
    // One row per key column. A foreign key's target names every referenced
    // column, so the rows of one constraint are gathered before anything is
    // recorded against its columns.
    struct Constraint {
        unsigned int table = 0;
        QChar kind;
        QList<int> columns;
        QString referencedSchema;
        QString referencedRelation;
        QStringList referencedColumns;
    };
    QList<unsigned int> order;
    QHash<unsigned int, Constraint> constraints;

    forEachRow(chunks, [&](const db::ResultChunk& chunk, int row) {
        bool tableOk = false;
        bool constraintOk = false;
        bool columnOk = false;
        const unsigned int table = text(chunk, row, 0).toUInt(&tableOk);
        const unsigned int constraintOid = text(chunk, row, 1).toUInt(&constraintOk);
        const QString kind = text(chunk, row, 2);
        const int column = text(chunk, row, 3).toInt(&columnOk);
        if (!tableOk || !constraintOk || !columnOk || kind.size() != 1) {
            return;
        }

        auto it = constraints.find(constraintOid);
        if (it == constraints.end()) {
            order.append(constraintOid);
            it = constraints.insert(constraintOid,
                                    Constraint{.table = table,
                                               .kind = kind.at(0),
                                               .columns = {},
                                               .referencedSchema = text(chunk, row, 4),
                                               .referencedRelation = text(chunk, row, 5),
                                               .referencedColumns = {}});
        }
        it->columns.append(column);
        if (!chunk.isNull(row, 6)) {
            it->referencedColumns.append(text(chunk, row, 6));
        }
    });

    QHash<unsigned int, TableKeys> keys;
    for (const unsigned int constraintOid : order) {
        const Constraint& constraint = constraints.value(constraintOid);
        TableKeys& table = keys[constraint.table];
        const QString target = reference(constraint.referencedSchema,
                                         constraint.referencedRelation,
                                         constraint.referencedColumns);
        for (const int column : constraint.columns) {
            ColumnKey& key = table[column];
            switch (constraint.kind.toLatin1()) {
            case 'p':
                key.primary = true;
                break;
            case 'u':
                key.unique = true;
                break;
            case 'f':
                if (!constraint.referencedRelation.isEmpty()) {
                    appendUnique(key.references, target);
                }
                break;
            default:
                break;
            }
        }
    }
    return keys;
}

QList<ColumnFacts> tableColumnFacts(const QList<db::ColumnMeta>& result,
                                    const QList<ColumnInfo>& columns,
                                    const QList<ForeignKeyInfo>& foreignKeys) {
    // Gathered per constraint first, for the same reason as above: the target
    // of a two-column key names both columns.
    QMap<QString, QStringList> referencedColumns;
    for (const ForeignKeyInfo& key : foreignKeys) {
        referencedColumns[key.constraintName].append(key.referencedColumn);
    }

    QList<ColumnFacts> facts;
    facts.reserve(result.size());
    for (const db::ColumnMeta& meta : result) {
        ColumnFacts entry;
        for (const ColumnInfo& column : columns) {
            if (column.name == meta.name) {
                entry.type = column.type;
                entry.key.primary = column.isPrimaryKey;
                entry.key.unique = column.isUnique;
                break;
            }
        }
        for (const ForeignKeyInfo& key : foreignKeys) {
            if (key.column != meta.name) {
                continue;
            }
            const QString target = reference(key.referencedSchema,
                                             key.referencedRelation,
                                             referencedColumns.value(key.constraintName));
            appendUnique(entry.key.references, target);
        }
        facts.append(entry);
    }
    return facts;
}

QList<TypeRef> ColumnFactsCache::unaskedTypes(const QList<db::ColumnMeta>& columns) const {
    QList<TypeRef> types;
    for (const db::ColumnMeta& column : columns) {
        const TypeRef type{.oid = column.typeOid, .modifier = column.typeModifier};
        if (type.oid != 0 && !m_askedTypes.contains(type) && !types.contains(type)) {
            types.append(type);
        }
    }
    return types;
}

QList<unsigned int> ColumnFactsCache::unaskedTables(const QList<db::ColumnMeta>& columns) const {
    QList<unsigned int> tables;
    for (const db::ColumnMeta& column : columns) {
        if (column.tableOid != 0 && !m_askedTables.contains(column.tableOid) &&
            !tables.contains(column.tableOid)) {
            tables.append(column.tableOid);
        }
    }
    return tables;
}

void ColumnFactsCache::markAsked(const QList<TypeRef>& types, const QList<unsigned int>& tables) {
    for (const TypeRef& type : types) {
        m_askedTypes.insert(type);
    }
    for (const unsigned int table : tables) {
        m_askedTables.insert(table);
    }
}

void ColumnFactsCache::addTypes(const QHash<TypeRef, QString>& types) {
    for (auto it = types.constBegin(); it != types.constEnd(); ++it) {
        m_types.insert(it.key(), it.value());
    }
}

void ColumnFactsCache::addKeys(const QList<unsigned int>& asked,
                               const QHash<unsigned int, TableKeys>& keys) {
    for (const unsigned int table : asked) {
        m_keys.insert(table, keys.value(table));
    }
}

QList<ColumnFacts> ColumnFactsCache::factsFor(const QList<db::ColumnMeta>& columns) const {
    QList<ColumnFacts> facts;
    facts.reserve(columns.size());
    for (const db::ColumnMeta& column : columns) {
        ColumnFacts entry;
        entry.type = m_types.value(TypeRef{.oid = column.typeOid, .modifier = column.typeModifier});
        // A computed column has a type and nothing else: it belongs to no
        // table, so it is part of no key.
        if (column.tableOid != 0 && column.columnAttNum > 0) {
            const auto table = m_keys.constFind(column.tableOid);
            if (table != m_keys.constEnd()) {
                entry.key = table->value(column.columnAttNum);
            }
        }
        facts.append(entry);
    }
    return facts;
}

void ColumnFactsCache::clear() {
    m_askedTypes.clear();
    m_askedTables.clear();
    m_types.clear();
    m_keys.clear();
}

} // namespace bazashi::app
