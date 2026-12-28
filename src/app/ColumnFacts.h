// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <cstdint>

#include "app/SchemaCatalog.h"
#include "db/api/ResultChunk.h"

namespace bazashi::app {

/// The one mark a result header shows for a column's keys.
///
/// One, not several: a header has room for a single small mark before the
/// name. A column that is both is shown as the stronger kind, primary before
/// foreign before unique, and the tooltip names every key it belongs to.
enum class KeyMark : std::uint8_t { None = 0, Primary = 1, Foreign = 2, Unique = 3 };

/// Which keys of its source table one column takes part in.
struct ColumnKey {
    bool primary = false;
    bool unique = false;
    /// Each foreign key the column belongs to, as the referenced table and
    /// columns: "app.customer(id)". Empty when it references nothing.
    QStringList references;

    [[nodiscard]] bool isForeign() const noexcept { return !references.isEmpty(); }
    [[nodiscard]] KeyMark mark() const noexcept;
    bool operator==(const ColumnKey&) const = default;
};

/// What a result header says about one column besides its name.
struct ColumnFacts {
    /// The server's name for the type, e.g. "timestamp with time zone".
    /// Empty while it is not known.
    QString type;
    ColumnKey key;

    [[nodiscard]] bool isEmpty() const noexcept {
        return type.isEmpty() && key.mark() == KeyMark::None;
    }
    bool operator==(const ColumnFacts&) const = default;
};

/// The header's tooltip: "bigint · primary key", "integer · foreign key →
/// app.customer(id)", "text · unique", or just the type. Plain text, for the
/// caller to escape -- the names in it come from the server.
[[nodiscard]] QString describeColumn(const ColumnFacts& facts);

/// A type as a result column carries it.
struct TypeRef {
    unsigned int oid = 0;
    int modifier = -1;
    bool operator==(const TypeRef&) const = default;
};

[[nodiscard]] inline size_t qHash(const TypeRef& type, size_t seed = 0) noexcept {
    return ::qHash(type.oid, seed) ^ ::qHash(type.modifier, seed + 1);
}

/// The keys of one table, by column number.
using TableKeys = QHash<int, ColumnKey>;

/// Parses the result of `resultTypesQuery`: type, modifier, name.
[[nodiscard]] QHash<TypeRef, QString> parseResultTypes(const QList<db::ResultChunkPtr>& chunks);

/// Parses the result of `resultKeysQuery` into each table's keys. A table
/// with no keys has no entry; the caller knows which it asked about.
[[nodiscard]] QHash<unsigned int, TableKeys>
parseResultKeys(const QList<db::ResultChunkPtr>& chunks);

/// Header facts for a browse tab's page, from what the tab already loaded for
/// its own table: the column list (types, primary and unique keys) and the
/// foreign keys. Matched by name, because every column of a browse page is a
/// column of that one table.
[[nodiscard]] QList<ColumnFacts> tableColumnFacts(const QList<db::ColumnMeta>& result,
                                                  const QList<ColumnInfo>& columns,
                                                  const QList<ForeignKeyInfo>& foreignKeys);

/// What one connection has learnt about result columns.
///
/// Types by (oid, modifier) and keys by table, so that another page of the
/// same result, or another query over the same tables, asks the server
/// nothing. A table or type is asked about once: one that has been asked
/// about and failed stays unanswered rather than being asked again on every
/// page, which is what a role without catalog access would otherwise cost.
class ColumnFactsCache {
public:
    /// The distinct types and tables of `columns` nobody has asked about yet.
    /// A computed column (table oid 0) has a type and no table.
    [[nodiscard]] QList<TypeRef> unaskedTypes(const QList<db::ColumnMeta>& columns) const;
    [[nodiscard]] QList<unsigned int> unaskedTables(const QList<db::ColumnMeta>& columns) const;

    /// Records that these are being asked about, so a second result arriving
    /// before the first answer does not ask again.
    void markAsked(const QList<TypeRef>& types, const QList<unsigned int>& tables);

    void addTypes(const QHash<TypeRef, QString>& types);
    /// `asked` are the tables the query was about, so that one without keys
    /// is known to have none.
    void addKeys(const QList<unsigned int>& asked, const QHash<unsigned int, TableKeys>& keys);

    /// Whatever is known for `columns`, one entry per column.
    [[nodiscard]] QList<ColumnFacts> factsFor(const QList<db::ColumnMeta>& columns) const;

    void clear();

private:
    QSet<TypeRef> m_askedTypes;
    QSet<unsigned int> m_askedTables;
    QHash<TypeRef, QString> m_types;
    QHash<unsigned int, TableKeys> m_keys;
};

} // namespace bazashi::app
