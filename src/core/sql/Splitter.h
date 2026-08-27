// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

#include <optional>
#include <vector>

namespace bazashi::core::sql {

/// One statement's position in the editor buffer.
struct Statement {
    int offsetUtf16 = 0;
    int lengthUtf16 = 0;
    /// 1-based line the statement starts on, so an error position can be
    /// reported against the user's document rather than the fragment we sent.
    int firstLineOneBased = 1;

    [[nodiscard]] QStringView view(QStringView source) const {
        return source.mid(offsetUtf16, lengthUtf16);
    }

    [[nodiscard]] bool contains(int cursorUtf16) const {
        return cursorUtf16 >= offsetUtf16 && cursorUtf16 <= offsetUtf16 + lengthUtf16;
    }
};

/// Splits SQL into statements at top-level semicolons.
///
/// A real lexer rather than a `split(';')`, because every one of these is
/// ordinary SQL and every one of them breaks naive splitting:
///
///   'it''s'                  a doubled quote inside a string
///   E'a\'b'                  a backslash escape, only legal in an E-string
///   "odd;name"               a semicolon inside a quoted identifier
///   -- comment; here         a semicolon in a line comment
///   /* nested /* */ */       PostgreSQL block comments nest
///   $$ body; here $$         dollar quoting, the usual way to write a function
///
/// Note what this is *not*: a security boundary. Statements go to the server
/// through the extended protocol, which refuses multi-statement text outright,
/// so a bug here produces a clear server error rather than an extra statement
/// nobody asked for. See docs/adr/0009.
[[nodiscard]] std::vector<Statement> split(QStringView sql);

/// The statement to run for a given cursor position.
///
/// The rule, in order: the statement containing the cursor; otherwise the
/// nearest one before it; otherwise the first one after it. Pressing Run with
/// the caret parked on the blank line after a query should run that query, not
/// nothing.
[[nodiscard]] std::optional<Statement> statementAt(QStringView sql, int cursorUtf16);

} // namespace bazashi::core::sql
