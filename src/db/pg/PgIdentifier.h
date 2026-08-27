// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace bazashi::db::pg {

/// Quotes a value as a SQL string literal.
///
/// Catalog queries are built by string composition -- they select *from* the
/// catalogs by name, and the extended protocol's parameters cannot be used for
/// every position we need. That makes correct quoting load-bearing rather than
/// stylistic: a schema called `o'brien` must not end the literal, and a table
/// name is attacker-controlled the moment anyone connects to a database they
/// did not create.
[[nodiscard]] QString quoteLiteral(QStringView value);

/// Quotes a value as a SQL identifier, always. Unconditional quoting means
/// "Mixed Case" and "select" behave the same as an ordinary name, and removes
/// the question of which names need it.
[[nodiscard]] QString quoteIdentifier(QStringView value);

/// schema.relation, both parts quoted.
[[nodiscard]] QString qualifiedName(QStringView schema, QStringView relation);

} // namespace bazashi::db::pg
