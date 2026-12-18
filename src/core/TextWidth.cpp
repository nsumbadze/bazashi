// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/TextWidth.h"

#include <QChar>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <iterator>

namespace bazashi::core {
namespace {

struct Range {
    char32_t first;
    char32_t last;
};

/// Code points two columns wide: East Asian Wide (W) and Fullwidth (F) from
/// Unicode's EastAsianWidth.txt, which since Unicode 9 also marks the emoji
/// that display as emoji by default. Sorted, so lookup is a binary search.
///
/// A few blocks are given whole where the assigned characters in them are W
/// and the gaps are unassigned, because an unassigned code point is not going
/// to be in a result and a shorter table is one somebody can check.
///
/// One range a line, unformatted, so it can be read against the source.
// clang-format off
constexpr std::array kWide{
    Range{0x1100, 0x115F},    // Hangul Jamo initial consonants
    Range{0x231A, 0x231B},    // watch, hourglass
    Range{0x2329, 0x232A},    // angle brackets
    Range{0x23E9, 0x23EC},
    Range{0x23F0, 0x23F0},
    Range{0x23F3, 0x23F3},
    Range{0x25FD, 0x25FE},
    Range{0x2614, 0x2615},
    Range{0x2648, 0x2653},    // zodiac
    Range{0x267F, 0x267F},
    Range{0x2693, 0x2693},
    Range{0x26A1, 0x26A1},
    Range{0x26AA, 0x26AB},
    Range{0x26BD, 0x26BE},
    Range{0x26C4, 0x26C5},
    Range{0x26CE, 0x26CE},
    Range{0x26D4, 0x26D4},
    Range{0x26EA, 0x26EA},
    Range{0x26F2, 0x26F3},
    Range{0x26F5, 0x26F5},
    Range{0x26FA, 0x26FA},
    Range{0x26FD, 0x26FD},
    Range{0x2705, 0x2705},
    Range{0x270A, 0x270B},
    Range{0x2728, 0x2728},
    Range{0x274C, 0x274C},
    Range{0x274E, 0x274E},
    Range{0x2753, 0x2755},
    Range{0x2757, 0x2757},
    Range{0x2795, 0x2797},
    Range{0x27B0, 0x27B0},
    Range{0x27BF, 0x27BF},
    Range{0x2B1B, 0x2B1C},
    Range{0x2B50, 0x2B50},
    Range{0x2B55, 0x2B55},
    Range{0x2E80, 0x303E},    // CJK radicals, punctuation, ideographic space
    Range{0x3041, 0x33FF},    // kana, bopomofo, CJK compatibility
    Range{0x3400, 0x4DBF},    // CJK extension A
    Range{0x4E00, 0x9FFF},    // CJK unified ideographs
    Range{0xA000, 0xA4CF},    // Yi
    Range{0xA960, 0xA97F},    // Hangul Jamo extended A
    Range{0xAC00, 0xD7A3},    // Hangul syllables
    Range{0xF900, 0xFAFF},    // CJK compatibility ideographs
    Range{0xFE10, 0xFE19},    // vertical forms
    Range{0xFE30, 0xFE6F},    // CJK compatibility forms, small forms
    Range{0xFF00, 0xFF60},    // fullwidth forms
    Range{0xFFE0, 0xFFE6},    // fullwidth signs
    Range{0x16FE0, 0x16FE4},
    Range{0x16FF0, 0x16FF1},
    Range{0x17000, 0x18CFF},  // Tangut, Khitan
    Range{0x18D00, 0x18D08},
    Range{0x1AFF0, 0x1B2FF},  // kana supplement and extensions, Nushu
    Range{0x1F004, 0x1F004},
    Range{0x1F0CF, 0x1F0CF},
    Range{0x1F18E, 0x1F18E},
    Range{0x1F191, 0x1F19A},
    Range{0x1F200, 0x1F202},
    Range{0x1F210, 0x1F23B},
    Range{0x1F240, 0x1F248},
    Range{0x1F250, 0x1F251},
    Range{0x1F260, 0x1F265},
    Range{0x1F300, 0x1F320},  // emoji: the pictographs block has text-
    Range{0x1F32D, 0x1F335},  // presentation symbols scattered through it,
    Range{0x1F337, 0x1F37C},  // which are one column and are the gaps here
    Range{0x1F37E, 0x1F393},
    Range{0x1F3A0, 0x1F3CA},
    Range{0x1F3CF, 0x1F3D3},
    Range{0x1F3E0, 0x1F3F0},
    Range{0x1F3F4, 0x1F3F4},
    Range{0x1F3F8, 0x1F43E},
    Range{0x1F440, 0x1F440},
    Range{0x1F442, 0x1F4FC},
    Range{0x1F4FF, 0x1F53D},
    Range{0x1F54B, 0x1F54E},
    Range{0x1F550, 0x1F567},
    Range{0x1F57A, 0x1F57A},
    Range{0x1F595, 0x1F596},
    Range{0x1F5A4, 0x1F5A4},
    Range{0x1F5FB, 0x1F64F},  // ... emoticons
    Range{0x1F680, 0x1F6C5},  // transport and map symbols
    Range{0x1F6CC, 0x1F6CC},
    Range{0x1F6D0, 0x1F6D2},
    Range{0x1F6D5, 0x1F6D7},
    Range{0x1F6DC, 0x1F6DF},
    Range{0x1F6EB, 0x1F6EC},
    Range{0x1F6F4, 0x1F6FC},
    Range{0x1F7E0, 0x1F7EB},  // coloured circles and squares
    Range{0x1F7F0, 0x1F7F0},
    Range{0x1F90C, 0x1F93A},  // supplemental symbols and pictographs
    Range{0x1F93C, 0x1F945},
    Range{0x1F947, 0x1F9FF},
    Range{0x1FA70, 0x1FAFF},  // symbols and pictographs extended A
    Range{0x20000, 0x2FFFD},  // CJK extensions B onwards
    Range{0x30000, 0x3FFFD},  // CJK extension G onwards
};
// clang-format on

/// The search below assumes this, and a range pasted out of order would make
/// it silently miss every range after it.
constexpr bool sortedAndDisjoint() {
    for (std::size_t i = 0; i < kWide.size(); ++i) {
        if (kWide[i].first > kWide[i].last || (i > 0 && kWide[i].first <= kWide[i - 1].last)) {
            return false;
        }
    }
    return true;
}
static_assert(sortedAndDisjoint(), "kWide must be sorted and its ranges must not overlap");

[[nodiscard]] bool isWide(char32_t codePoint) noexcept {
    // The last range that starts at or before the code point is the only one
    // that can contain it.
    const auto after = std::ranges::distance(
        kWide.begin(), std::ranges::upper_bound(kWide, codePoint, std::less<>{}, &Range::first));
    if (after == 0) {
        return false;
    }
    return codePoint <= kWide.at(static_cast<std::size_t>(after - 1)).last;
}

} // namespace

int terminalWidth(char32_t codePoint) noexcept {
    switch (QChar::category(codePoint)) {
    case QChar::Mark_NonSpacing: // combining accents, variation selectors
    case QChar::Mark_Enclosing:
    case QChar::Other_Control:
        return 0;
    case QChar::Other_Format:
        // Zero-width joiner, bidi marks, the zero-width space. The soft
        // hyphen is the exception every terminal makes: it is shown.
        return codePoint == 0x00AD ? 1 : 0;
    default:
        break;
    }
    // Hangul medial vowels and final consonants. A syllable written in
    // decomposed form is an initial (wide) followed by these, and draws as
    // one two-column block.
    if ((codePoint >= 0x1160 && codePoint <= 0x11FF) ||
        (codePoint >= 0xD7B0 && codePoint <= 0xD7FF)) {
        return 0;
    }
    return isWide(codePoint) ? 2 : 1;
}

qsizetype terminalWidth(QStringView text) noexcept {
    qsizetype width = 0;
    const qsizetype size = text.size();
    for (qsizetype i = 0; i < size; ++i) {
        const QChar unit = text.at(i);
        char32_t codePoint = unit.unicode();
        // A pair is one code point. An unpaired half is measured on its own,
        // as one column: it will be written as a replacement character.
        if (unit.isHighSurrogate() && i + 1 < size && text.at(i + 1).isLowSurrogate()) {
            codePoint = QChar::surrogateToUcs4(unit, text.at(i + 1));
            ++i;
        }
        width += terminalWidth(codePoint);
    }
    return width;
}

} // namespace bazashi::core
