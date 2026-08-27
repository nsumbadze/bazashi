// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/QuerySourceSpan.h"

namespace bazashi::core {

QString QuerySourceSpan::normalizeNewlines(const QString& text) {
    QString normalized = text;
    normalized.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return normalized;
}

std::optional<SourceLocation>
QuerySourceSpan::locationFromPgPosition(int pgPositionOneBased) const {
    // PostgreSQL uses 0 to mean "no position", so it is not merely out of range.
    if (pgPositionOneBased <= 0) {
        return std::nullopt;
    }

    // Walk code points, counting UTF-16 units. A surrogate pair is one
    // character to PostgreSQL and two units to Qt; counting units directly
    // would drift by one for every supplementary-plane character before the
    // error.
    int characterIndex = 0;
    int utf16Offset = 0;
    int lineOffset = 0;         // Newlines seen before utf16Offset.
    int lastLineStartUtf16 = 0; // UTF-16 offset just after the last newline.

    const int size = static_cast<int>(submittedText.size());
    while (utf16Offset < size) {
        ++characterIndex;
        if (characterIndex == pgPositionOneBased) {
            break;
        }

        const QChar unit = submittedText.at(utf16Offset);
        if (unit == QLatin1Char('\n')) {
            ++lineOffset;
            lastLineStartUtf16 = utf16Offset + 1;
        }

        // A high surrogate followed by a low surrogate is one character.
        if (unit.isHighSurrogate() && utf16Offset + 1 < size &&
            submittedText.at(utf16Offset + 1).isLowSurrogate()) {
            utf16Offset += 2;
        } else {
            utf16Offset += 1;
        }
    }

    // Two accepting cases. The loop breaks with characterIndex equal to the
    // requested position when the character exists. Otherwise it ran to the end
    // of the text, and a position exactly one past the last character is still
    // legitimate: it is what the server reports for "unexpected end of input",
    // and it is where the caret belongs. Anything further is a position we
    // cannot honour, and guessing would be worse than declining.
    const bool foundCharacter = characterIndex == pgPositionOneBased;
    const bool isJustPastEnd = utf16Offset == size && pgPositionOneBased == characterIndex + 1;

    if (!foundCharacter && !isJustPastEnd) {
        return std::nullopt;
    }

    SourceLocation location;
    location.offsetUtf16 = editorOffsetUtf16 + utf16Offset;
    location.lineOneBased = editorFirstLineOneBased + lineOffset;
    location.columnOneBased = utf16Offset - lastLineStartUtf16 + 1;
    return location;
}

} // namespace bazashi::core
