// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

#include <optional>

namespace bazashi::core::sql {

/// Which rows of a result a console asks for: `limit` rows from `offset`.
/// A limit of zero means all of them.
struct RowWindow {
    qint64 offset = 0;
    qint64 limit = 0;

    friend bool operator==(const RowWindow&, const RowWindow&) = default;
};

/// Whether a statement can be asked for one page of its rows by appending
/// `LIMIT`/`OFFSET` to it.
///
/// Only a plain read qualifies: it starts with SELECT, WITH, VALUES or TABLE,
/// the classifier calls it a read, and it has no LIMIT, OFFSET, FETCH, FOR
/// (UPDATE, SHARE, ...) or INTO of its own outside parentheses. Anything else
/// runs exactly as written. Wrong in the safe direction: a column that
/// happens to be called `offset` makes a statement unpageable, never a
/// statement with a limit of its own paged twice.
///
/// Why the text and not a row cap on the result: a cap stops the statement by
/// cancelling it, and cancelling a statement inside an open transaction
/// aborts the transaction. A LIMIT is the server stopping by itself.
[[nodiscard]] bool isPageable(QStringView statement);

/// The statement as sent for `window`, or nothing when it is not pageable or
/// the window is everything from the first row. The clauses go on lines of
/// their own: a statement that ends in a `--` comment would otherwise comment
/// them out. Appended, never inserted, so a server error position inside the
/// statement still points at the same character in the editor.
[[nodiscard]] std::optional<QString> withRowWindow(QStringView statement, RowWindow window);

} // namespace bazashi::core::sql
