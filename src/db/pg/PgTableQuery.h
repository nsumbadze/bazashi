// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "db/api/TableQuery.h"

namespace bazashi::db::pg {

/// Composes a browse query for PostgreSQL.
///
/// Identifiers are quoted, because a column called `order` or `Mixed Case` is
/// ordinary and unquoted SQL would fail on both. Values are **bound**, never
/// quoted into the text: the identifier and the value are two different
/// problems and only one of them can be solved by escaping.
[[nodiscard]] BoundStatement selectPage(const TableQuery& query);

/// The same filters and sort with no LIMIT, for a consumer that streams the
/// result somewhere rather than holding it. Never for the grid.
[[nodiscard]] BoundStatement selectAll(const TableQuery& query);

/// The number of rows the same filters match, for the paging footer. Sorting,
/// limit and offset are irrelevant to a count and are left out rather than
/// making the server do work whose result is discarded.
[[nodiscard]] BoundStatement countRows(const TableQuery& query);

} // namespace bazashi::db::pg
