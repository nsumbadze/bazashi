// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

namespace bazashi::core::sql {

/// Replaces the secrets a statement is known to carry.
///
/// Conservative and **necessarily incomplete**. No redactor can find every way
/// a credential reaches a statement, so this covers the forms that are common
/// enough to be worth naming — whatever follows `PASSWORD` however it is
/// quoted, `password=` in a connection string, a `scheme://user:pass@` URL,
/// and the option lists of `dblink` and `postgres_fdw`, also inside strings,
/// comments and DO blocks — and the product says plainly that history can be
/// turned off and cleared rather than pretending the list is exhaustive.
///
/// Reads the statement with the same lexer the splitter uses. One too deeply
/// nested to follow comes back as a placeholder, never as it was.
///
/// See docs/03-architecture.md. The guarantee is "these forms are removed",
/// not "this statement is now safe to publish".
[[nodiscard]] QString redactSecrets(QStringView statement);

} // namespace bazashi::core::sql
