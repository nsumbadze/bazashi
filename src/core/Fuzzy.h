// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>
#include <QStringView>

#include <optional>

namespace bazashi::core {

/// Where a query matched, and how well.
struct FuzzyMatch {
    /// Higher is better. Only comparable between matches against the same
    /// query -- the scale carries no meaning of its own.
    int score = 0;
    /// Indices into the searched text, ascending, one per query character.
    /// The palette underlines exactly these, so an approximate answer here
    /// would be visible as underlines under the wrong letters.
    QList<qsizetype> positions;
};

/// Case-insensitive subsequence match, scored for how a person reads a list.
///
/// "cp" should find "Command palette" ahead of "Copy path of current file",
/// which greedy left-to-right matching gets wrong: it takes the first `p` it
/// sees rather than the one that starts a word. This is therefore a small
/// dynamic program over (query x text) -- both are short, and being optimal is
/// what makes the ranking predictable enough to trust with the Enter key.
///
/// Returns nothing when the query is not a subsequence of the text. An empty
/// query matches everything with score 0, so an unfiltered palette lists every
/// command in registration order.
[[nodiscard]] std::optional<FuzzyMatch> fuzzyMatch(QStringView query, QStringView text);

/// Whether `query` is a subsequence of `text`, and nothing more.
///
/// The same question fuzzyMatch answers, without the dynamic program that
/// works out *how well* it matched. A caller that only hides rows -- the
/// sidebar filter -- was paying for a ranking it then discarded, at a couple
/// of milliseconds per keystroke on a schema with a few hundred tables.
///
/// Use fuzzyMatch when the order of the results matters, which for the command
/// palette it very much does.
[[nodiscard]] bool fuzzyMatches(QStringView query, QStringView text) noexcept;

} // namespace bazashi::core
