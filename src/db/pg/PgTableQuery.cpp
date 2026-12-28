// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgTableQuery.h"

#include <QStringList>

#include "db/pg/PgIdentifier.h"

namespace bazashi::db::pg {
namespace {

/// Not a backslash: `ESCAPE '\'` is an unterminated literal to a server with
/// standard_conforming_strings off.
constexpr QLatin1Char kLikeEscape('!');

/// Wraps a search term in wildcards, escaping the ones already in it.
///
/// Binding a value stops it changing the *statement*; it does not stop ILIKE
/// reading `%` and `_` inside that value as pattern characters. Someone
/// filtering for "50%" means a percent sign, not "50 followed by anything", so
/// the metacharacters in the term are escaped and only the wildcards this
/// function adds are left to act as wildcards.
QString likePattern(const QString& term, bool leadingWildcard) {
    QString escaped;
    escaped.reserve(term.size() + 2);
    for (const QChar c : term) {
        if (c == kLikeEscape || c == QLatin1Char('%') || c == QLatin1Char('_')) {
            escaped.append(kLikeEscape);
        }
        escaped.append(c);
    }
    if (leadingWildcard) {
        escaped.prepend(QLatin1Char('%'));
    }
    escaped.append(QLatin1Char('%'));
    return escaped;
}

/// Appends one filter's SQL and its bound value, if it has one.
QString filterClause(const ColumnFilter& filter, QList<std::optional<QByteArray>>& parameters) {
    const QString column = quoteIdentifier(filter.column);

    switch (filter.op) {
    case FilterOperator::IsNull:
        return column + QStringLiteral(" IS NULL");
    case FilterOperator::IsNotNull:
        return column + QStringLiteral(" IS NOT NULL");
    default:
        break;
    }

    const auto bind = [&parameters](const QString& value) {
        parameters.append(value.toUtf8());
        return QStringLiteral("$%1").arg(parameters.size());
    };

    switch (filter.op) {
    case FilterOperator::Equals:
        // Cast to text on the left rather than guessing the column's type: a
        // filter box holds text, and `id = $1` on an integer column would fail
        // for anything the user has half-typed.
        return QStringLiteral("%1::text = %2").arg(column, bind(filter.value));
    case FilterOperator::NotEquals:
        return QStringLiteral("%1::text <> %2").arg(column, bind(filter.value));
    // No cast, unlike the equality pair above. `<` and `>` are questions about
    // *order*, and text order is not the column's order: `"id"::text < '100'`
    // excludes 20 and includes 1000, which is a filter quietly answering a
    // different question. The parameter is sent untyped, so the server infers
    // it from the column and compares the way the column compares. A value
    // that is not of the column's type is an error the user is told about,
    // which is the honest outcome -- the text cast made it a wrong answer
    // instead.
    case FilterOperator::LessThan:
        return QStringLiteral("%1 < %2").arg(column, bind(filter.value));
    case FilterOperator::LessOrEqual:
        return QStringLiteral("%1 <= %2").arg(column, bind(filter.value));
    case FilterOperator::GreaterThan:
        return QStringLiteral("%1 > %2").arg(column, bind(filter.value));
    case FilterOperator::GreaterOrEqual:
        return QStringLiteral("%1 >= %2").arg(column, bind(filter.value));
    case FilterOperator::Contains:
        parameters.append(likePattern(filter.value, true).toUtf8());
        return QStringLiteral("%1::text ILIKE $%2 ESCAPE '!'").arg(column).arg(parameters.size());
    case FilterOperator::StartsWith:
        parameters.append(likePattern(filter.value, false).toUtf8());
        return QStringLiteral("%1::text ILIKE $%2 ESCAPE '!'").arg(column).arg(parameters.size());
    case FilterOperator::OneOf:
    case FilterOperator::NotOneOf: {
        const QStringList elements = splitValueList(filter.value);
        if (elements.isEmpty()) {
            // `IN ()` is a syntax error, and `IN (NULL)` would silently match
            // nothing. An empty list is no filter at all.
            return {};
        }
        QStringList placeholders;
        placeholders.reserve(elements.size());
        for (const QString& element : elements) {
            placeholders.append(bind(element));
        }
        return QStringLiteral("%1::text %2 (%3)")
            .arg(column,
                 filter.op == FilterOperator::OneOf ? QStringLiteral("IN")
                                                    : QStringLiteral("NOT IN"),
                 placeholders.join(QStringLiteral(", ")));
    }
    case FilterOperator::IsNull:
    case FilterOperator::IsNotNull:
        break;
    }
    return {};
}

QString whereClause(const TableQuery& query, QList<std::optional<QByteArray>>& parameters) {
    QStringList clauses;
    for (const ColumnFilter& filter : query.filters) {
        if (filter.column.isEmpty()) {
            continue;
        }
        const QString clause = filterClause(filter, parameters);
        if (!clause.isEmpty()) {
            clauses.append(clause);
        }
    }
    if (clauses.isEmpty()) {
        return {};
    }
    return QStringLiteral("\nWHERE ") + clauses.join(QStringLiteral("\n  AND "));
}

} // namespace

namespace {

/// The SELECT both selectPage() and selectAll() need, without the paging.
BoundStatement selectBody(const TableQuery& query) {
    BoundStatement statement;
    if (!query.isValid()) {
        return statement;
    }

    QString sql =
        QStringLiteral("SELECT *\nFROM %1").arg(qualifiedName(query.schema, query.relation));
    sql += whereClause(query, statement.parameters);

    QStringList order;
    for (const ColumnSort& column : query.sort) {
        if (column.column.isEmpty()) {
            continue;
        }
        order.append(QStringLiteral("%1 %2").arg(quoteIdentifier(column.column),
                                                 column.direction == SortDirection::Descending
                                                     ? QStringLiteral("DESC")
                                                     : QStringLiteral("ASC")));
    }
    if (!order.isEmpty()) {
        sql += QStringLiteral("\nORDER BY ") + order.join(QStringLiteral(", "));
    }

    statement.sql = sql;
    return statement;
}

} // namespace

BoundStatement selectPage(const TableQuery& query) {
    BoundStatement statement = selectBody(query);
    if (statement.sql.isEmpty()) {
        return statement;
    }

    // LIMIT and OFFSET are numbers we chose, not user text, so they are
    // written in directly -- binding them would be ceremony without a threat.
    // They are clamped because a negative offset is a syntax error and an
    // unbounded limit defeats the point of paging.
    statement.sql +=
        QStringLiteral("\nLIMIT %1 OFFSET %2").arg(qMax(1, query.limit)).arg(qMax(0, query.offset));
    return statement;
}

BoundStatement selectAll(const TableQuery& query) {
    // No LIMIT at all. Only for a consumer that streams what comes back -- an
    // export writing chunks to a file -- never for the grid, which would hold
    // every row of it in memory.
    return selectBody(query);
}

BoundStatement countRows(const TableQuery& query) {
    BoundStatement statement;
    if (!query.isValid()) {
        return statement;
    }

    QString sql =
        QStringLiteral("SELECT count(*)\nFROM %1").arg(qualifiedName(query.schema, query.relation));
    sql += whereClause(query, statement.parameters);
    statement.sql = sql;
    return statement;
}

} // namespace bazashi::db::pg
