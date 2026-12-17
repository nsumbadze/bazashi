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
       col_description(a.attrelid, a.attnum) AS comment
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
