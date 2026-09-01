// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QString>
#include <QStringView>

#include <cstdint>

namespace bazashi::core::sql {

/// What the editor should offer at a given point.
enum class CompletionKind : std::uint8_t {
    /// Keywords, relations and columns together. The default, because most of
    /// a statement is not immediately after a clause keyword.
    Anything,
    /// Straight after FROM, JOIN, UPDATE, INTO or TABLE.
    Relations,
    /// After `something.` -- the columns of whatever `something` refers to.
    Columns,
};

/// Where the cursor is, in terms of what would be useful to suggest.
struct CompletionContext {
    CompletionKind kind = CompletionKind::Anything;

    /// The partial identifier under the cursor. Empty when the cursor sits on
    /// whitespace or punctuation, which still offers a list -- pressing the
    /// key to see what is available is a normal thing to do.
    QString prefix;
    /// UTF-16 offset where `prefix` starts. What gets replaced on accept.
    int prefixOffset = 0;

    /// For Columns: the identifier before the dot, which may be a table name,
    /// a schema name, or an alias.
    QString qualifier;

    /// True when the cursor is inside a string literal or a comment, where a
    /// suggestion list is noise -- and accepting one would corrupt the text.
    bool suppressed = false;
};

/// Reads backwards from the cursor to decide what to suggest.
///
/// Deliberately not a parser. A completion that only worked on syntactically
/// valid SQL would be silent exactly when it is wanted, because the statement
/// is incomplete while it is being typed. This looks at the few tokens before
/// the cursor and nothing else.
[[nodiscard]] CompletionContext completionAt(QStringView text, int cursorUtf16);

/// Aliases declared in the text: `FROM app.customer c` gives `c` → `app.customer`.
///
/// Used so that `c.` can offer the right columns. An alias that shadows a real
/// table name wins, because that is what it does in the statement too.
[[nodiscard]] QHash<QString, QString> aliasesIn(QStringView text);

} // namespace bazashi::core::sql
