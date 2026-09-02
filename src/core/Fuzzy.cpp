// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Fuzzy.h"

#include <algorithm>
#include <limits>
#include <vector>

namespace bazashi::core {
namespace {

/// The score of a single character match, before any positional bonus.
constexpr int kMatchScore = 16;
/// Matching immediately after the previous match. Runs read as words.
constexpr int kConsecutiveBonus = 30;
/// Matching the first letter of a word: "cp" -> "Command palette".
constexpr int kWordStartBonus = 25;
/// Same letter, same case. A weak signal, deliberately weaker than position.
constexpr int kExactCaseBonus = 4;
/// Per character skipped between matches, and before the first one.
constexpr int kGapPenalty = 2;

constexpr int kNoMatch = std::numeric_limits<int>::min() / 4;

/// True when text[index] begins a word: the start of the string, the character
/// after a separator, or the upper-case letter of a camelCase boundary.
bool startsWord(QStringView text, qsizetype index) {
    if (index == 0) {
        return true;
    }
    const QChar previous = text[index - 1];
    if (!previous.isLetterOrNumber()) {
        return true;
    }
    return text[index].isUpper() && previous.isLower();
}

int characterScore(QStringView query, QStringView text, qsizetype i, qsizetype j) {
    int score = kMatchScore;
    if (startsWord(text, j)) {
        score += kWordStartBonus;
    }
    if (query[i] == text[j]) {
        score += kExactCaseBonus;
    }
    return score;
}

} // namespace

bool fuzzyMatches(QStringView query, QStringView text) noexcept {
    if (query.isEmpty()) {
        return true;
    }
    if (query.size() > text.size()) {
        return false;
    }

    // A single forward walk. Greedy is correct here in a way it is not for
    // scoring: whether *some* alignment exists does not depend on which
    // occurrence is taken, only whether one is left for each remaining
    // character.
    qsizetype at = 0;
    for (const QChar c : text) {
        if (c.toCaseFolded() == query.at(at).toCaseFolded()) {
            ++at;
            if (at == query.size()) {
                return true;
            }
        }
    }
    return false;
}

std::optional<FuzzyMatch> fuzzyMatch(QStringView query, QStringView text) {
    if (query.isEmpty()) {
        return FuzzyMatch{};
    }
    if (query.size() > text.size()) {
        return std::nullopt;
    }

    const qsizetype n = query.size();
    const qsizetype m = text.size();

    // best[i][j] is the best score for matching query[0..i] with query[i]
    // landing exactly on text[j]; predecessor[i][j] is the text index query
    // [i-1] used to get there, so the positions can be walked back rather than
    // re-derived. Storing the predecessor is what keeps the reported
    // highlight positions and the reported score describing the same match.
    std::vector<int> best(static_cast<size_t>(n * m), kNoMatch);
    std::vector<qsizetype> predecessor(static_cast<size_t>(n * m), -1);

    const auto at = [m](qsizetype i, qsizetype j) { return static_cast<size_t>((i * m) + j); };

    for (qsizetype i = 0; i < n; ++i) {
        // The best non-adjacent predecessor for column j, carried forward
        // instead of recomputed: carry_j = max(carry_{j-1}, best[i-1][j-2])
        // - kGapPenalty. Without this the recurrence is O(n * m^2).
        int carry = kNoMatch;
        qsizetype carryIndex = -1;

        for (qsizetype j = 0; j < m; ++j) {
            if (i > 0 && j >= 1) {
                int candidate = carry;
                qsizetype candidateIndex = carryIndex;
                if (j >= 2 && best[at(i - 1, j - 2)] > candidate) {
                    candidate = best[at(i - 1, j - 2)];
                    candidateIndex = j - 2;
                }
                carry = candidate > kNoMatch ? candidate - kGapPenalty : kNoMatch;
                carryIndex = candidate > kNoMatch ? candidateIndex : -1;
            }

            if (query[i].toCaseFolded() != text[j].toCaseFolded()) {
                continue;
            }

            int score = kNoMatch;
            qsizetype previous = -1;

            if (i == 0) {
                // Text skipped before the first match is charged, so an early
                // match outranks a late one when all else is equal.
                score = characterScore(query, text, i, j) - (static_cast<int>(j) * kGapPenalty);
            } else {
                if (j >= 1 && best[at(i - 1, j - 1)] > kNoMatch) {
                    score = best[at(i - 1, j - 1)] + characterScore(query, text, i, j) +
                            kConsecutiveBonus;
                    previous = j - 1;
                }
                if (carry > kNoMatch) {
                    const int gapped = carry + characterScore(query, text, i, j);
                    if (gapped > score) {
                        score = gapped;
                        previous = carryIndex;
                    }
                }
            }

            if (score > kNoMatch) {
                best[at(i, j)] = score;
                predecessor[at(i, j)] = previous;
            }
        }
    }

    qsizetype endIndex = -1;
    int endScore = kNoMatch;
    for (qsizetype j = 0; j < m; ++j) {
        if (best[at(n - 1, j)] > endScore) {
            endScore = best[at(n - 1, j)];
            endIndex = j;
        }
    }
    if (endIndex < 0) {
        return std::nullopt;
    }

    FuzzyMatch match;
    match.score = endScore;
    match.positions.resize(n);

    qsizetype j = endIndex;
    for (qsizetype i = n - 1; i >= 0; --i) {
        match.positions[i] = j;
        j = predecessor[at(i, j)];
    }

    return match;
}

} // namespace bazashi::core
