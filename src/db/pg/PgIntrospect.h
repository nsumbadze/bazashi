// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringList>

#include "db/api/TableQuery.h"

namespace bazashi::db::pg::introspect {

/// Catalog queries for the schema sidebar.
///
/// pg_catalog rather than information_schema throughout: the catalogs are
/// faster, they expose relkind directly (so a partitioned table can be shown as
/// one rather than being invisible), and information_schema hides anything the
/// current role cannot access in ways that make an empty sidebar ambiguous.
///
/// Names go in as parameters, never as text: how a literal is read depends on
/// standard_conforming_strings, which a role or a database can turn off.
///
/// These return SQL rather than results because the connection layer owns
/// execution. Keeping the catalog knowledge here and the plumbing there is what
/// lets the second adapter supply its own without touching the tree model.
///
/// **Every function is written pg_catalog.*, and its arguments are cast to the
/// types it declares.** Unqualified, `quote_ident(relname)` resolves to
/// anybody's `quote_ident(name)` on the search_path, because an exact match
/// beats the catalog's `quote_ident(text)`: opening the sidebar would then run
/// their code as this user. The session these run on also has its search_path
/// pinned (PgSession::restrictToCatalog), which covers the operators.

/// Schemas, ordered with the ones people actually use first.
/// Every database on the server this connection is attached to.
///
/// PostgreSQL cannot switch database on an open connection, so browsing
/// another one means opening another connection. This query is what lets the
/// user pick which, rather than retyping the server details.
[[nodiscard]] QString databasesQuery(bool includeTemplates);

[[nodiscard]] QString schemasQuery(bool includeSystemSchemas);

/// Relations in a schema: ordinary and partitioned tables, views, materialised
/// views and foreign tables, each tagged with its relkind.
[[nodiscard]] BoundStatement relationsQuery(QStringView schema, bool includeToast);

/// Columns of one relation, with type, nullability, default, comment, and
/// primary-key and unique-constraint membership.
[[nodiscard]] BoundStatement columnsQuery(QStringView schema, QStringView relation);

/// Every relation and column the editor might suggest, in one query.
///
/// `schemas` narrows it to the connection's chosen set; empty means every
/// non-system schema. Rows come back ordered by schema, relation and column
/// position, so the catalog is built by walking them once.
[[nodiscard]] BoundStatement completionQuery(const QStringList& schemas, bool includeSystemSchemas);

/// A relation's indexes, with the server's own definition of each.
[[nodiscard]] BoundStatement indexesQuery(QStringView schema, QStringView relation);

/// A relation's constraints -- keys, unique, check, exclude -- with the
/// server's own definition of each.
[[nodiscard]] BoundStatement constraintsQuery(QStringView schema, QStringView relation);

/// Everything a relation's DDL needs, as one row holding one JSON document.
///
/// One statement, so the script describes one snapshot of the catalog: three
/// separate queries could straddle an ALTER and produce a table that never
/// existed. JSON rather than a dozen result sets because the parts nest --
/// columns, constraints, indexes, comments -- and a flat UNION would need a
/// column per field of every part.
///
/// Every fragment comes from the server's own functions: `format_type`,
/// `pg_get_expr`, `pg_get_constraintdef`, `pg_get_indexdef`,
/// `pg_get_partkeydef`, `pg_get_viewdef`. Identifiers arrive already quoted by
/// `quote_ident` and comments by `quote_literal`, so nothing on this side has
/// to know which names are keywords. The shape is read by
/// `core::sql::parseTableDefinition`; the two change together.
///
/// Zero rows means the relation does not exist (or is not visible).
/// Every catalog column used exists in PostgreSQL 13.
[[nodiscard]] BoundStatement tableDefinitionQuery(QStringView schema, QStringView relation);

/// The foreign keys leaving a relation, one row per referencing column.
///
/// Multi-column keys produce one row per column with a shared position, which
/// is what lets a caller tell "two single-column keys" from "one two-column
/// key" -- following the second by one column would land on the wrong row.
[[nodiscard]] BoundStatement foreignKeysQuery(QStringView schema, QStringView relation);

/// The server's own name for each (type oid, type modifier) pair in `$1` and
/// `$2`, two arrays of equal length: one row per pair, as type oid, modifier
/// and `format_type`'s answer. Asked of the server because a hand-written oid
/// table is wrong about every domain, enum and extension type.
[[nodiscard]] QString resultTypesQuery();

/// The primary, foreign and unique keys of every table in `$1`, an oid array:
/// one row per key column, as table oid, constraint oid, kind (`p`, `f`, `u`),
/// column number, and -- for a foreign key -- the referenced schema, relation
/// and column at the same position.
[[nodiscard]] QString resultKeysQuery();

/// The sessions holding up backend `$1`, one row each: pid, user, state,
/// seconds in that state (-1 when unknown) and the start of their query.
///
/// pg_blocking_pids is the server's own answer -- it knows lock queues, group
/// locking and which waits are on whom -- so nothing here re-derives it from
/// pg_locks. Its argument is bound, never interpolated.
[[nodiscard]] QString blockersQuery();

/// Human label for a pg_class.relkind value.
[[nodiscard]] QString relationKindLabel(QChar relkind);

} // namespace bazashi::db::pg::introspect
