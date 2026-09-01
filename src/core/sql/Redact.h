// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

namespace bazashi::core::sql {

/// Replaces the secrets a statement is known to carry.
///
/// Conservative and **necessarily incomplete**. No redactor can find every way
/// a credential reaches a statement, so this covers the forms that are common
/// enough to be worth naming — `PASSWORD 'x'`, a `postgres://user:pass@` URL,
/// and the option lists of `dblink` and `postgres_fdw` — and the product says
/// plainly that history can be turned off and cleared rather than pretending
/// the list is exhaustive.
///
/// See docs/03-architecture.md. The guarantee is "these forms are removed",
/// not "this statement is now safe to publish".
[[nodiscard]] QString redactSecrets(QStringView statement);

} // namespace bazashi::core::sql
