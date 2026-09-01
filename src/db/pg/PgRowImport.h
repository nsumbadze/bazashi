// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "db/api/RowImport.h"

namespace bazashi::db::pg {

/// Turns a batch of parsed rows into one multi-row INSERT.
///
/// Three properties, all checked rather than intended:
///
///  * **Every value is bound.** A file being imported is the least trusted
///    input this application handles -- it did not even come from a person at
///    a keyboard -- and it is on a path that writes.
///
///  * **Columns are named.** An INSERT without a column list depends on the
///    table's column order, which changes the moment somebody adds a column,
///    and then quietly writes every value one position to the left.
///
///  * **Parameters are left untyped**, so PostgreSQL infers each one from the
///    column it is going into and applies that type's own input function.
///    Guessing types on this side would mean reimplementing the parser for
///    dates, numerics and arrays, and disagreeing with the server about them.
///
/// The caller runs the batches inside one transaction and checks that each
/// reports ImportPlan::expectedRows. Anything else means the statement did not
/// do what it said, and the whole import is rolled back.
[[nodiscard]] ImportPlan planImport(const ImportTarget& target, const QList<ImportRow>& rows);

} // namespace bazashi::db::pg
