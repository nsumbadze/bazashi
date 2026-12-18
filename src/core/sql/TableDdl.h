// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QChar>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace bazashi::core::sql {

/// A relation's definition as the catalog describes it, ready to be spelled
/// out as a CREATE script.
///
/// Every string here is a fragment the *server* produced: identifiers already
/// quoted by `quote_ident`, comments already quoted by `quote_literal`, types
/// from `format_type`, expressions from `pg_get_expr`, constraints from
/// `pg_get_constraintdef`, indexes from `pg_get_indexdef`. Nothing in this file
/// decides how to spell a type or whether a name is a keyword; it only puts
/// the pieces in the order CREATE TABLE wants them. Reassembling those
/// fragments from catalog columns is how a client ends up describing a table
/// that is not the one on the server.

struct DdlColumn {
    QString name;              ///< Quoted.
    QString type;              ///< format_type.
    QString collation;         ///< Quoted, qualified; empty when the type's own.
    QString defaultExpression; ///< pg_get_expr; for a generated column, its expression.
    bool notNull = false;
    /// attidentity: 'a' (ALWAYS), 'd' (BY DEFAULT) or null.
    QChar identity;
    /// attgenerated: 's' (STORED), 'v' (VIRTUAL, PostgreSQL 18) or null.
    QChar generated;
    /// False for a column that came only from a parent: it belongs to the
    /// parent's script, and repeating it would make it local on replay.
    bool isLocal = true;
    QString comment; ///< Quoted literal; empty when none.
};

struct DdlConstraint {
    QString name;       ///< Quoted.
    QChar type;         ///< contype: p, u, x, c, f.
    QString definition; ///< pg_get_constraintdef.
};

struct TableDefinition {
    /// relkind: r, p, v, m, f, …
    QChar kind;
    /// relpersistence: p (permanent), u (unlogged), t (temporary).
    QChar persistence = QChar(u'p');
    QString name;           ///< schema.relation, both quoted.
    QString partitionKey;   ///< pg_get_partkeydef, for a partitioned table.
    QString partitionOf;    ///< The parent, quoted, for a partition.
    QString partitionBound; ///< "FOR VALUES …", for a partition.
    QStringList inherits;   ///< Parents, quoted, in inheritance order.
    QString viewDefinition; ///< pg_get_viewdef, for a view.
    QString comment;        ///< Quoted literal; empty when none.
    QList<DdlColumn> columns;
    QList<DdlConstraint> constraints;
    QStringList indexes; ///< pg_get_indexdef, without a terminator.
};

/// A script, or the reason there is none. Never both: a half script that runs
/// is worse than an error, because it creates something.
struct DdlScript {
    QString text;
    QString problem;
    [[nodiscard]] bool isUsable() const { return problem.isEmpty() && !text.isEmpty(); }
};

/// Reads the JSON document `db::pg::introspect::tableDefinitionQuery` returns.
/// A document missing a part it must have is refused rather than read as
/// empty: an absent "columns" is a broken query, not a table without columns.
[[nodiscard]] std::optional<TableDefinition> parseTableDefinition(const QByteArray& json,
                                                                  QString* problem = nullptr);

/// The CREATE script for `table`: the statement itself, then the indexes no
/// constraint already creates, then the comments. Tables, partitioned tables,
/// views and materialized views; anything else is a `problem`, named.
[[nodiscard]] DdlScript createScript(const TableDefinition& table);

} // namespace bazashi::core::sql
