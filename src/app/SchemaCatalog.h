// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QChar>
#include <QList>
#include <QString>

#include <optional>

#include "core/sql/TableDdl.h"
#include "db/api/ResultChunk.h"

namespace bazashi::app {

/// Schema information, in a shape the interface can render without knowing
/// which engine produced it.
///
/// This exists because the sidebar was reading catalog rows by column index and
/// calling into db/pg directly for its labels -- engine-specific knowledge in a
/// widget, which is exactly what the adapter boundary is meant to prevent. When
/// a second engine arrives, this file changes and the tree does not.

struct SchemaInfo {
    QString name;
};

struct RelationInfo {
    QString name;
    QString schema;
    QChar kind;        ///< PostgreSQL relkind; opaque to the interface.
    QString kindLabel; ///< "table", "view", "materialized view", …
    /// The planner's row estimate, or -1 when the relation has never been
    /// analyzed. Not a count: listing a schema must not scan every table in
    /// it, and an estimate that says so is more useful than a number that
    /// takes a minute to arrive.
    double approximateRows = -1;
    [[nodiscard]] bool isView() const;
};

struct ColumnInfo {
    QString name;
    QString type;
    bool notNull = false;
    bool isPrimaryKey = false;
    /// Part of a UNIQUE constraint. A unique index alone does not count: it
    /// is not a key the catalog describes as one.
    bool isUnique = false;
};

/// Parsers for the catalog results the connection returns. Column positions are
/// an implementation detail of the query, so they live next to it.
[[nodiscard]] QList<SchemaInfo> parseSchemas(const QList<db::ResultChunkPtr>& chunks);
[[nodiscard]] QList<RelationInfo> parseRelations(const QList<db::ResultChunkPtr>& chunks,
                                                 const QString& schema);
[[nodiscard]] QList<ColumnInfo> parseColumns(const QList<db::ResultChunkPtr>& chunks);

/// One database on the server.
struct DatabaseInfo {
    QString name;
    QString owner;
    QString encoding;
    /// Human-readable, or empty when this role cannot read its size.
    QString size;
    bool isTemplate = false;
};

[[nodiscard]] QList<DatabaseInfo> parseDatabases(const QList<db::ResultChunkPtr>& chunks);

/// One column of one foreign key.
struct ForeignKeyInfo {
    QString constraintName;
    QString column;
    QString referencedSchema;
    QString referencedRelation;
    QString referencedColumn;
    /// 1-based position within its constraint. A multi-column key has several
    /// rows sharing a constraint name; following one column of such a key
    /// would land on the wrong row, so callers check this.
    int position = 1;
};

[[nodiscard]] QList<ForeignKeyInfo> parseForeignKeys(const QList<db::ResultChunkPtr>& chunks);

/// The single-column foreign key on `column`, if there is exactly one.
///
/// Returns nothing for a column that is part of a composite key: "go to the
/// referenced row" needs every column of the key, and this view has one cell.
[[nodiscard]] std::optional<ForeignKeyInfo> followableKeyFor(const QList<ForeignKeyInfo>& keys,
                                                             const QString& column);

/// The CREATE script for the result of `Connection::requestTableDefinition`,
/// or the reason there is none. No row means the relation is not there, which
/// is reported as such rather than as an empty script.
[[nodiscard]] core::sql::DdlScript parseTableDdl(const QList<db::ResultChunkPtr>& chunks);

} // namespace bazashi::app
