// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringView>

namespace bazashi::core {

/// How many terminal columns one code point occupies: 0, 1 or 2.
///
/// What a monospaced terminal, an editor or a chat code block gives a
/// character, which is not what `QString::size()` counts. That counts UTF-16
/// units, so it calls an emoji two because it is a surrogate pair -- right by
/// accident -- and calls a CJK ideograph one, and an accented letter written
/// as `e` plus a combining acute two. A text table padded by that count has a
/// ragged right edge on the first row that is not ASCII.
///
/// - 2 for East Asian Wide and Fullwidth characters (CJK, Hangul syllables,
///   kana, fullwidth forms) and for emoji that display as emoji by default.
/// - 0 for combining marks, enclosing marks, format characters such as the
///   zero-width joiner, Hangul medial vowels and control characters.
/// - 1 for everything else, which includes Georgian, Cyrillic, Greek, Latin
///   with precomposed accents, and an unpaired surrogate.
///
/// This is wcwidth(3), which Qt does not provide, and it shares wcwidth's one
/// known approximation: a multi-code-point emoji sequence -- a family joined
/// by ZWJ, a flag made of two regional indicators -- measures as the sum of
/// its parts, where a modern terminal draws one glyph two columns wide.
[[nodiscard]] int terminalWidth(char32_t codePoint) noexcept;

/// The terminal width of a whole string, decoding surrogate pairs.
[[nodiscard]] qsizetype terminalWidth(QStringView text) noexcept;

} // namespace bazashi::core
