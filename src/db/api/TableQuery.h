// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

namespace bazashi::db {

/// How a filter compares a column to a value.
///
/// A closed set rather than free text. The user picks an operator and supplies
/// a value; the value is bound, so no combination of the two can change what
/// the statement does. A free-text "WHERE clause" box would hand the parser
/// user input and put us back where we started.
enum class FilterOperator : std::uint8_t {
    Equals,
    NotEquals,
    LessThan,
    LessOrEqual,
    GreaterThan,
    GreaterOrEqual,
    Contains,   ///< ILIKE '%value%'
    StartsWith, ///< ILIKE 'value%'
    IsNull,     ///< takes no value
    IsNotNull,  ///< takes no value
    /// One of several values, written comma-separated. The list is split on
    /// this side and every element bound on its own, so a comma in the box
    /// cannot become a comma in the statement.
    OneOf,
    NotOneOf,
};

/// Splits an OneOf/NotOneOf value into its elements.
///
/// Empty elements are dropped and surrounding spaces trimmed, because "1, 2,"
/// is what people actually type. An element that must keep its spaces or its
/// commas can be double-quoted, the way a CSV field is.
[[nodiscard]] QStringList splitValueList(const QString& value);

[[nodiscard]] const char* toString(FilterOperator op) noexcept;

/// True when the operator compares against a value the user supplies. IS NULL
/// does not, and offering it a value box would be a box that does nothing.
[[nodiscard]] bool takesValue(FilterOperator op) noexcept;

struct ColumnFilter {
    QString column;
    FilterOperator op = FilterOperator::Equals;
    /// Ignored when the operator takes no value.
    QString value;
};

enum class SortDirection : std::uint8_t { Ascending, Descending };

struct ColumnSort {
    QString column;
    SortDirection direction = SortDirection::Ascending;
};

/// One page of one relation, described rather than written.
///
/// The point of describing it is that sorting, filtering and paging stay
/// *structured*: clicking a column header changes one field here, not a string
/// the user would then have to re-edit. Composing SQL from this is the
/// adapter's job, because the quoting and the paging syntax are engine
/// specific -- see db/pg/PgTableQuery.
struct TableQuery {
    QString schema;
    QString relation;

    QList<ColumnFilter> filters;
    QList<ColumnSort> sort;

    /// Rows per page. Bounded on purpose: a browse view that fetches an entire
    /// table the moment it opens is a browse view that hangs on the first
    /// large table someone clicks.
    /// The same number as app::Settings' default browse page, which this
    /// layer cannot see.
    int limit = 500;
    int offset = 0;

    [[nodiscard]] bool isValid() const { return !schema.isEmpty() && !relation.isEmpty(); }
};

/// A statement and the values to bind to it.
struct BoundStatement {
    QString sql;
    /// `std::nullopt` is SQL NULL. Positional, matching `$1`, `$2`, ….
    QList<std::optional<QByteArray>> parameters;
};

} // namespace bazashi::db
