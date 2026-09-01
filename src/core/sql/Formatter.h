// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

namespace bazashi::core::sql {

/// Lays a statement out so it can be read.
///
/// Deliberately conservative. A formatter that rewrites a statement is a
/// formatter people stop trusting with anything they did not write themselves,
/// so this only ever changes whitespace and the case of keywords it is certain
/// about — never the text of a literal, an identifier, a comment or a
/// dollar-quoted body, and never the order of anything.
///
/// It is not a parser. It puts the major clauses on their own lines, indents
/// what is inside brackets, and leaves everything else where it was. On a
/// statement it does not recognise the result is the statement it was given.
[[nodiscard]] QString format(QStringView statement);

} // namespace bazashi::core::sql
