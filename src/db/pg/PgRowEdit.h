// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "db/api/RowEdit.h"

namespace bazashi::db::pg {

/// Turns queued edits into statements for PostgreSQL.
///
/// Two properties matter more than anything else here, and both are checked
/// rather than intended:
///
///  * **Every UPDATE and DELETE is qualified by a primary key.** A grid edit
///    that matched on the displayed values would change every row that
///    happened to look the same, and there is no undo outside a transaction.
///    A relation without a primary key is refused outright.
///
///  * **Values are bound, identities included.** The value in a cell is user
///    input on a path that writes.
///
/// The caller runs the result inside a transaction and checks that each
/// statement affected exactly `EditPlan::expectedRowsPerStatement` rows. A
/// statement that affects none means the row changed underneath the user; one
/// that affects several means the identity was not unique after all. Either
/// way the whole set is rolled back.
[[nodiscard]] EditPlan planEdits(const ChangeSet& changes);

} // namespace bazashi::db::pg
