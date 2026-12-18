// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgIntrospect.h"

#include "db/pg/PgIdentifier.h"

namespace bazashi::db::pg::introspect {

QString schemasQuery(bool includeSystemSchemas) {
    // Ordered so that the schemas a developer works in come first. Sorting
    // alphabetically would bury "app" under "information_schema".
    const QString filter =
        includeSystemSchemas
            ? QStringLiteral("true")
            : QStringLiteral("n.nspname NOT IN ('pg_catalog', 'information_schema') "
                             "AND n.nspname NOT LIKE 'pg\\_toast%' "
                             "AND n.nspname NOT LIKE 'pg\\_temp%'");

    return QStringLiteral(R"SQL(
SELECT n.nspname AS name,
       pg_catalog.pg_get_userbyid(n.nspowner) AS owner,
       obj_description(n.oid, 'pg_namespace') AS comment,
       (n.nspname IN ('pg_catalog', 'information_schema')) AS is_system
  FROM pg_catalog.pg_namespace n
 WHERE %1
 ORDER BY is_system, n.nspname
)SQL")
        .arg(filter);
}

QString relationsQuery(QStringView schema, bool includeToast) {
    const QString kinds = includeToast ? QStringLiteral("'r', 'p', 'v', 'm', 'f', 't'")
                                       : QStringLiteral("'r', 'p', 'v', 'm', 'f'");

    // The relation's own partitions are hidden: they belong under their parent,
    // not beside it, and listing a hundred monthly partitions next to the table
    // makes the schema unreadable.
    return QStringLiteral(R"SQL(
SELECT c.relname AS name,
       c.relkind::text AS kind,
       obj_description(c.oid, 'pg_class') AS comment,
       pg_catalog.pg_get_userbyid(c.relowner) AS owner,
       -- The planner's own estimate, not COUNT(*). Listing a schema must not
       -- cost a full scan of every table in it, and -1 means never analyzed,
       -- which is a different thing from empty and is shown as such.
       c.reltuples AS approximate_rows
  FROM pg_catalog.pg_class c
  JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
 WHERE n.nspname = %1
   AND c.relkind IN (%2)
   AND NOT EXISTS (
        SELECT 1 FROM pg_catalog.pg_inherits i WHERE i.inhrelid = c.oid)
 ORDER BY c.relkind, c.relname
)SQL")
        .arg(quoteLiteral(schema), kinds);
}

QString indexesQuery(QStringView schema, QStringView relation) {
    // pg_get_indexdef rather than reassembling the definition from pg_index:
    // the server already knows how to spell an expression index, a partial
    // index and an operator class, and rebuilding that is how a structure view
    // ends up lying about what is actually there.
    return QStringLiteral(R"SQL(
SELECT c2.relname AS name,
       i.indisunique AS is_unique,
       i.indisprimary AS is_primary,
       pg_catalog.pg_get_indexdef(i.indexrelid) AS definition
  FROM pg_catalog.pg_index i
  JOIN pg_catalog.pg_class c ON c.oid = i.indrelid
  JOIN pg_catalog.pg_class c2 ON c2.oid = i.indexrelid
  JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
 WHERE n.nspname = %1
   AND c.relname = %2
 ORDER BY i.indisprimary DESC, c2.relname
)SQL")
        .arg(quoteLiteral(schema), quoteLiteral(relation));
}

QString constraintsQuery(QStringView schema, QStringView relation) {
    // Every constraint kind, not only foreign keys: a CHECK nobody can see is
    // a rejected INSERT with no explanation.
    return QStringLiteral(R"SQL(
SELECT con.conname AS name,
       CASE con.contype
            WHEN 'p' THEN 'primary key'
            WHEN 'f' THEN 'foreign key'
            WHEN 'u' THEN 'unique'
            WHEN 'c' THEN 'check'
            WHEN 'x' THEN 'exclude'
            ELSE con.contype::text
       END AS kind,
       pg_catalog.pg_get_constraintdef(con.oid) AS definition
  FROM pg_catalog.pg_constraint con
  JOIN pg_catalog.pg_class c ON c.oid = con.conrelid
  JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
 WHERE n.nspname = %1
   AND c.relname = %2
 ORDER BY con.contype, con.conname
)SQL")
        .arg(quoteLiteral(schema), quoteLiteral(relation));
}

QString completionQuery(const QStringList& schemas, bool includeSystemSchemas) {
    // One round trip for every name the editor might suggest: relation and
    // column together, so a database with four hundred tables costs one query
    // rather than four hundred and one. Ordered so that the catalog can be
    // built by walking the rows once.
    QString filter = includeSystemSchemas
                         ? QStringLiteral("true")
                         : QStringLiteral("n.nspname NOT IN ('pg_catalog', 'information_schema') "
                                          "AND n.nspname NOT LIKE 'pg\\_toast%' "
                                          "AND n.nspname NOT LIKE 'pg\\_temp%'");

    if (!schemas.isEmpty()) {
        QStringList quoted;
        quoted.reserve(schemas.size());
        for (const QString& schema : schemas) {
            quoted.append(quoteLiteral(schema));
        }
        // The user's own choice of schemas, honoured here too: suggesting a
        // table from a schema the sidebar is hiding is offering something they
        // have said they do not want to see.
        filter = QStringLiteral("n.nspname IN (%1)").arg(quoted.join(QStringLiteral(", ")));
    }

    return QStringLiteral(R"SQL(
SELECT n.nspname AS schema_name,
       c.relname AS relation_name,
       a.attname AS column_name
  FROM pg_catalog.pg_class c
  JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
  LEFT JOIN pg_catalog.pg_attribute a
         ON a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped
 WHERE c.relkind IN ('r', 'p', 'v', 'm', 'f')
   AND %1
 ORDER BY n.nspname, c.relname, a.attnum
)SQL")
        .arg(filter);
}

QString columnsQuery(QStringView schema, QStringView relation) {
    return QStringLiteral(R"SQL(
SELECT a.attname AS name,
       pg_catalog.format_type(a.atttypid, a.atttypmod) AS type,
       a.attnotnull AS not_null,
       COALESCE(pk.is_primary_key, false) AS is_primary_key,
       pg_catalog.pg_get_expr(d.adbin, d.adrelid) AS default_expression,
       col_description(a.attrelid, a.attnum) AS comment,
       COALESCE(uq.is_unique, false) AS is_unique
  FROM pg_catalog.pg_attribute a
  JOIN pg_catalog.pg_class c ON c.oid = a.attrelid
  JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
  LEFT JOIN pg_catalog.pg_attrdef d
         ON d.adrelid = a.attrelid AND d.adnum = a.attnum
  LEFT JOIN LATERAL (
        SELECT true AS is_primary_key
          FROM pg_catalog.pg_constraint con
         WHERE con.conrelid = a.attrelid
           AND con.contype = 'p'
           AND a.attnum = ANY (con.conkey)
         LIMIT 1) pk ON true
  LEFT JOIN LATERAL (
        SELECT true AS is_unique
          FROM pg_catalog.pg_constraint con
         WHERE con.conrelid = a.attrelid
           AND con.contype = 'u'
           AND a.attnum = ANY (con.conkey)
         LIMIT 1) uq ON true
 WHERE n.nspname = %1
   AND c.relname = %2
   AND a.attnum > 0
   AND NOT a.attisdropped
 ORDER BY a.attnum
)SQL")
        .arg(quoteLiteral(schema), quoteLiteral(relation));
}

QString databasesQuery(bool includeTemplates) {
    // datallowconn matters: a database that refuses connections is one the
    // picker must not offer, because choosing it can only fail.
    return QStringLiteral(R"SQL(
SELECT d.datname AS name,
       pg_catalog.pg_get_userbyid(d.datdba) AS owner,
       pg_catalog.pg_encoding_to_char(d.encoding) AS encoding,
       CASE WHEN pg_catalog.has_database_privilege(d.datname, 'CONNECT')
            THEN pg_catalog.pg_size_pretty(pg_catalog.pg_database_size(d.datname))
            ELSE NULL END AS size,
       d.datistemplate AS is_template
  FROM pg_catalog.pg_database d
 WHERE d.datallowconn
   AND (%1 OR NOT d.datistemplate)
 ORDER BY d.datname
)SQL")
        .arg(includeTemplates ? QStringLiteral("true") : QStringLiteral("false"));
}

QString blockersQuery() {
    return QStringLiteral(R"SQL(
SELECT b.pid,
       b.usename,
       b.state,
       CASE WHEN b.state_change IS NULL THEN -1
            ELSE floor(extract(epoch FROM now() - b.state_change))::bigint END,
       left(b.query, 300)
  FROM pg_catalog.pg_stat_activity b
 WHERE b.pid = ANY (pg_catalog.pg_blocking_pids($1::int))
 ORDER BY b.pid
)SQL");
}

QString foreignKeysQuery(QStringView schema, QStringView relation) {
    // unnest WITH ORDINALITY over both key arrays at once, so a referencing
    // column is paired with the referenced column at the *same* position. A
    // pair of unrelated unnests would produce the cross product, which for a
    // two-column key is four rows and two of them wrong.
    return QStringLiteral(R"SQL(
SELECT con.conname AS constraint_name,
       src.attname AS column_name,
       tn.nspname AS referenced_schema,
       tc.relname AS referenced_relation,
       tgt.attname AS referenced_column,
       k.ord AS position
  FROM pg_catalog.pg_constraint con
  JOIN pg_catalog.pg_class c ON c.oid = con.conrelid
  JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
  JOIN pg_catalog.pg_class tc ON tc.oid = con.confrelid
  JOIN pg_catalog.pg_namespace tn ON tn.oid = tc.relnamespace
  CROSS JOIN LATERAL unnest(con.conkey, con.confkey) WITH ORDINALITY AS k(src_attnum, tgt_attnum, ord)
  JOIN pg_catalog.pg_attribute src
    ON src.attrelid = con.conrelid AND src.attnum = k.src_attnum
  JOIN pg_catalog.pg_attribute tgt
    ON tgt.attrelid = con.confrelid AND tgt.attnum = k.tgt_attnum
 WHERE con.contype = 'f'
   AND n.nspname = %1
   AND c.relname = %2
 ORDER BY con.conname, k.ord
)SQL")
        .arg(quoteLiteral(schema), quoteLiteral(relation));
}

QString tableDefinitionQuery(QStringView schema, QStringView relation) {
    // Notes on the choices, since each one is a way the script could be wrong:
    //
    // * COLLATE only when it differs from the type's own collation, which is
    //   what pg_dump does. Naming the default on every text column would be
    //   true and unreadable.
    // * NOT NULL comes from attnotnull, never from pg_constraint: PostgreSQL 17
    //   started recording it there as contype 'n', and listing it twice would
    //   make the script differ between servers for the same table.
    // * Only local columns and constraints. Inherited ones belong to the
    //   parent's DDL, and repeating them in a child's CREATE TABLE would merge
    //   them into local ones on replay.
    // * An index is left out when a constraint of this table owns it: the
    //   constraint already creates it, and a second CREATE INDEX would fail.
    //   conrelid matters -- a foreign key's conindid names the *referenced*
    //   table's index, which for a self-reference is one of ours.
    // * attgenerated, attidentity, relispartition and pg_get_partkeydef all
    //   exist in PostgreSQL 13. Version 18's virtual generated columns
    //   report 'v' and are spelled as such on the other side.
    return QStringLiteral(R"SQL(
SELECT json_build_object(
  'kind', c.relkind::text,
  'persistence', c.relpersistence::text,
  'name', quote_ident(n.nspname) || '.' || quote_ident(c.relname),
  'partition_key',
      CASE WHEN c.relkind = 'p' THEN pg_catalog.pg_get_partkeydef(c.oid) END,
  'partition_of', (
      SELECT quote_ident(pn.nspname) || '.' || quote_ident(pc.relname)
        FROM pg_catalog.pg_inherits i
        JOIN pg_catalog.pg_class pc ON pc.oid = i.inhparent
        JOIN pg_catalog.pg_namespace pn ON pn.oid = pc.relnamespace
       WHERE i.inhrelid = c.oid AND c.relispartition),
  'partition_bound',
      CASE WHEN c.relispartition THEN pg_catalog.pg_get_expr(c.relpartbound, c.oid) END,
  'inherits', COALESCE((
      SELECT json_agg(quote_ident(pn.nspname) || '.' || quote_ident(pc.relname)
                      ORDER BY i.inhseqno)
        FROM pg_catalog.pg_inherits i
        JOIN pg_catalog.pg_class pc ON pc.oid = i.inhparent
        JOIN pg_catalog.pg_namespace pn ON pn.oid = pc.relnamespace
       WHERE i.inhrelid = c.oid AND NOT c.relispartition), '[]'::json),
  'view_definition',
      CASE WHEN c.relkind IN ('v', 'm') THEN pg_catalog.pg_get_viewdef(c.oid, true) END,
  'comment', quote_literal(pg_catalog.obj_description(c.oid, 'pg_class')),
  'columns', COALESCE((
      SELECT json_agg(json_build_object(
                 'name', quote_ident(a.attname),
                 'type', pg_catalog.format_type(a.atttypid, a.atttypmod),
                 'collation',
                     CASE WHEN a.attcollation <> 0 AND a.attcollation <> t.typcollation
                          THEN quote_ident(cn.nspname) || '.' || quote_ident(co.collname) END,
                 'default', pg_catalog.pg_get_expr(d.adbin, d.adrelid),
                 'not_null', a.attnotnull,
                 'identity', a.attidentity::text,
                 'generated', a.attgenerated::text,
                 'local', a.attislocal,
                 'comment', quote_literal(pg_catalog.col_description(a.attrelid, a.attnum)))
             ORDER BY a.attnum)
        FROM pg_catalog.pg_attribute a
        JOIN pg_catalog.pg_type t ON t.oid = a.atttypid
        LEFT JOIN pg_catalog.pg_collation co ON co.oid = a.attcollation
        LEFT JOIN pg_catalog.pg_namespace cn ON cn.oid = co.collnamespace
        LEFT JOIN pg_catalog.pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum
       WHERE a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped), '[]'::json),
  'constraints', COALESCE((
      SELECT json_agg(json_build_object(
                 'name', quote_ident(con.conname),
                 'type', con.contype::text,
                 'definition', pg_catalog.pg_get_constraintdef(con.oid))
             ORDER BY strpos('puxcf', con.contype::text), con.conname)
        FROM pg_catalog.pg_constraint con
       WHERE con.conrelid = c.oid
         AND con.contype IN ('p', 'u', 'x', 'c', 'f')
         AND con.conislocal), '[]'::json),
  'indexes', COALESCE((
      SELECT json_agg(pg_catalog.pg_get_indexdef(i.indexrelid) ORDER BY ic.relname)
        FROM pg_catalog.pg_index i
        JOIN pg_catalog.pg_class ic ON ic.oid = i.indexrelid
       WHERE i.indrelid = c.oid
         AND NOT EXISTS (
             SELECT 1 FROM pg_catalog.pg_constraint con
              WHERE con.conindid = i.indexrelid
                AND con.conrelid = c.oid
                AND con.contype IN ('p', 'u', 'x'))), '[]'::json)
) AS definition
  FROM pg_catalog.pg_class c
  JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
 WHERE n.nspname = %1
   AND c.relname = %2
)SQL")
        .arg(quoteLiteral(schema), quoteLiteral(relation));
}

QString resultTypesQuery() {
    // The modifier is passed as given, -1 included, rather than as NULL:
    // format_type spells a modifier-less bpchar "character" only when it is
    // told a modifier was supplied, which is how psql shows it too.
    return QStringLiteral(R"SQL(
SELECT t.type_oid,
       t.type_modifier,
       pg_catalog.format_type(t.type_oid, t.type_modifier) AS type_name
  FROM unnest($1::pg_catalog.oid[], $2::pg_catalog.int4[]) AS t(type_oid, type_modifier)
)SQL");
}

QString resultKeysQuery() {
    // unnest over both key arrays at once pairs a referencing column with the
    // referenced column at the same position; confkey is NULL for primary and
    // unique keys, which unnest pads with NULLs rather than dropping the row.
    return QStringLiteral(R"SQL(
SELECT con.conrelid AS table_oid,
       con.oid AS constraint_oid,
       con.contype AS kind,
       k.attnum AS column_number,
       rn.nspname AS referenced_schema,
       rc.relname AS referenced_relation,
       ra.attname AS referenced_column
  FROM pg_catalog.pg_constraint con
  CROSS JOIN LATERAL unnest(con.conkey, con.confkey) WITH ORDINALITY AS k(attnum, refnum, ord)
  LEFT JOIN pg_catalog.pg_class rc ON rc.oid = con.confrelid
  LEFT JOIN pg_catalog.pg_namespace rn ON rn.oid = rc.relnamespace
  LEFT JOIN pg_catalog.pg_attribute ra
         ON ra.attrelid = con.confrelid AND ra.attnum = k.refnum
 WHERE con.conrelid = ANY ($1::pg_catalog.oid[])
   AND con.contype IN ('p', 'f', 'u')
 ORDER BY con.conrelid, con.contype, con.conname, k.ord
)SQL");
}

QString relationKindLabel(QChar relkind) {
    // Every kind the sidebar claims to list is named here. An unlisted kind
    // shows its raw letter rather than being silently mislabelled as a table.
    switch (relkind.toLatin1()) {
    case 'r':
        return QStringLiteral("table");
    case 'p':
        return QStringLiteral("partitioned table");
    case 'v':
        return QStringLiteral("view");
    case 'm':
        return QStringLiteral("materialized view");
    case 'f':
        return QStringLiteral("foreign table");
    case 't':
        return QStringLiteral("TOAST table");
    case 'S':
        return QStringLiteral("sequence");
    case 'i':
        return QStringLiteral("index");
    case 'c':
        return QStringLiteral("composite type");
    default:
        return QStringLiteral("relation (%1)").arg(relkind);
    }
}

} // namespace bazashi::db::pg::introspect
