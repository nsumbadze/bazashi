// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace bazashi::db::pg {

/// Quotes a value as a SQL identifier, always. Unconditional quoting means
/// "Mixed Case" and "select" behave the same as an ordinary name, and removes
/// the question of which names need it.
[[nodiscard]] QString quoteIdentifier(QStringView value);

/// schema.relation, both parts quoted.
[[nodiscard]] QString qualifiedName(QStringView schema, QStringView relation);

} // namespace bazashi::db::pg
