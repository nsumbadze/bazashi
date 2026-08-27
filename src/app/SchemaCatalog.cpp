// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SchemaCatalog.h"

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
        relations.append(RelationInfo{.name = cellAt(chunks, row, 0),
                                      .schema = schema,
                                      .kind = kind,
                                      .kindLabel = db::pg::introspect::relationKindLabel(kind)});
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
                                  .isPrimaryKey = isTrue(cellAt(chunks, row, 3))});
    }
    return columns;
}

} // namespace bazashi::app
