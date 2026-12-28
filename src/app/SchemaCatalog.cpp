// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SchemaCatalog.h"

#include <QObject>

#include "db/pg/PgIntrospect.h"

namespace bazashi::app {
namespace {

/// Reads one cell addressed by global row. Chunk boundaries are an artefact of
/// streaming and must not be visible to anything consuming a result.
QString cellAt(const QList<db::ResultChunkPtr>& chunks, int row, int column) {
    int seen = 0;
    for (const db::ResultChunkPtr& chunk : chunks) {
        if (row < seen + chunk->rowCount()) {
            return chunk->value(row - seen, column).text;
        }
        seen += chunk->rowCount();
    }
    return {};
}

int totalRows(const QList<db::ResultChunkPtr>& chunks) {
    int total = 0;
    for (const db::ResultChunkPtr& chunk : chunks) {
        total += chunk->rowCount();
    }
    return total;
}

/// PostgreSQL renders booleans as "t"/"f" in text format.
bool isTrue(const QString& text) {
    return text == QLatin1String("t") || text == QLatin1String("true");
}

} // namespace

bool RelationInfo::isView() const {
    return kind == QChar(u'v') || kind == QChar(u'm');
}

QList<SchemaInfo> parseSchemas(const QList<db::ResultChunkPtr>& chunks) {
    const int rows = totalRows(chunks);
    QList<SchemaInfo> schemas;
    schemas.reserve(rows);
    for (int row = 0; row < rows; ++row) {
        schemas.append(SchemaInfo{.name = cellAt(chunks, row, 0)});
    }
    return schemas;
}

QList<RelationInfo> parseRelations(const QList<db::ResultChunkPtr>& chunks, const QString& schema) {
    const int rows = totalRows(chunks);
    QList<RelationInfo> relations;
    relations.reserve(rows);

    for (int row = 0; row < rows; ++row) {
        const QString kindText = cellAt(chunks, row, 1);
        const QChar kind = kindText.isEmpty() ? QChar(u'r') : kindText.at(0);
        bool parsed = false;
        const double estimate = cellAt(chunks, row, 4).toDouble(&parsed);
        relations.append(RelationInfo{.name = cellAt(chunks, row, 0),
                                      .schema = schema,
                                      .kind = kind,
                                      .kindLabel = db::pg::introspect::relationKindLabel(kind),
                                      // Anything unparseable is "unknown", not
                                      // zero: an empty table and one nobody has
                                      // analyzed are different facts.
                                      .approximateRows = parsed ? estimate : -1});
    }
    return relations;
}

QList<ColumnInfo> parseColumns(const QList<db::ResultChunkPtr>& chunks) {
    const int rows = totalRows(chunks);
    QList<ColumnInfo> columns;
    columns.reserve(rows);

    for (int row = 0; row < rows; ++row) {
        columns.append(ColumnInfo{.name = cellAt(chunks, row, 0),
                                  .type = cellAt(chunks, row, 1),
                                  .notNull = isTrue(cellAt(chunks, row, 2)),
                                  .isPrimaryKey = isTrue(cellAt(chunks, row, 3)),
                                  .isUnique = isTrue(cellAt(chunks, row, 6))});
    }
    return columns;
}

QList<DatabaseInfo> parseDatabases(const QList<db::ResultChunkPtr>& chunks) {
    const int rows = totalRows(chunks);
    QList<DatabaseInfo> databases;
    databases.reserve(rows);

    for (int row = 0; row < rows; ++row) {
        databases.append(DatabaseInfo{.name = cellAt(chunks, row, 0),
                                      .owner = cellAt(chunks, row, 1),
                                      .encoding = cellAt(chunks, row, 2),
                                      .size = cellAt(chunks, row, 3),
                                      .isTemplate = isTrue(cellAt(chunks, row, 4))});
    }
    return databases;
}

QList<ForeignKeyInfo> parseForeignKeys(const QList<db::ResultChunkPtr>& chunks) {
    const int rows = totalRows(chunks);
    QList<ForeignKeyInfo> keys;
    keys.reserve(rows);

    for (int row = 0; row < rows; ++row) {
        bool ok = false;
        const int position = cellAt(chunks, row, 5).toInt(&ok);
        keys.append(ForeignKeyInfo{.constraintName = cellAt(chunks, row, 0),
                                   .column = cellAt(chunks, row, 1),
                                   .referencedSchema = cellAt(chunks, row, 2),
                                   .referencedRelation = cellAt(chunks, row, 3),
                                   .referencedColumn = cellAt(chunks, row, 4),
                                   .position = ok ? position : 1});
    }
    return keys;
}

std::optional<ForeignKeyInfo> followableKeyFor(const QList<ForeignKeyInfo>& keys,
                                               const QString& column) {
    const ForeignKeyInfo* found = nullptr;
    for (const ForeignKeyInfo& key : keys) {
        if (key.column != column) {
            continue;
        }
        if (found != nullptr) {
            // Two constraints on one column. Which one "the" referenced row
            // belongs to is not ours to guess.
            return std::nullopt;
        }
        found = &key;
    }
    if (found == nullptr) {
        return std::nullopt;
    }

    // Part of a composite key: following it needs every column of the key, and
    // a cell is one column. Offering the jump would take the user to a row
    // matched on half a key, which is a different row.
    for (const ForeignKeyInfo& key : keys) {
        if (key.constraintName == found->constraintName && key.column != found->column) {
            return std::nullopt;
        }
    }
    return *found;
}

core::sql::DdlScript parseTableDdl(const QList<db::ResultChunkPtr>& chunks) {
    if (totalRows(chunks) == 0) {
        return core::sql::DdlScript{
            .text = {},
            .problem = QObject::tr("The relation is not in the catalog. It may have been dropped "
                                   "or renamed; refresh the sidebar.")};
    }
    QString problem;
    const std::optional<core::sql::TableDefinition> table =
        core::sql::parseTableDefinition(cellAt(chunks, 0, 0).toUtf8(), &problem);
    if (!table) {
        return core::sql::DdlScript{.text = {}, .problem = problem};
    }
    return core::sql::createScript(*table);
}

} // namespace bazashi::app
