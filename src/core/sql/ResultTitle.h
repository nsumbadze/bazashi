// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

namespace bazashi::core::sql {

/// The longest title resultTitle returns, ellipsis included.
inline constexpr int kResultTitleMaxLength = 40;
/// The longest run of a statement's opening words used as a title.
inline constexpr int kResultTitleWordsLength = 24;

/// A short name for the result of `statement`: what the query reads.
///
///   select * from card_corner.changes          changes
///   from "Odd Name"                            Odd Name
///   from changes c join activity_run a on ...  changes + activity_run
///   from a, b, c                               a + 2 more
///   from generate_series(1, 10)                generate_series
///   from (select * from t) s                   t
///   with r as (...) select * from r            r
///   insert into t / update t / delete from t   t
///   table t                                    t
///   select 1, show search_path, values (1)     the opening words, cut short
///
/// Relations are named without their schema, with quotes removed, in the
/// order written; a relation named twice is named once. A UNION reads every
/// branch. Anything without a relation -- including a subquery with no FROM
/// of its own -- falls back to the statement's first words with comments
/// dropped and whitespace collapsed, cut to kResultTitleWordsLength. Never
/// longer than kResultTitleMaxLength, never empty.
///
/// A label, not an analysis: it reads with the splitter's lexical rules and a
/// handful of clause keywords, and when it is wrong the cost is a tab name.
[[nodiscard]] QString resultTitle(QStringView statement);

} // namespace bazashi::core::sql
