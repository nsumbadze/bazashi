// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include <optional>

#include "core/Error.h"

namespace bazashi::core {

/// Which slice of the editor buffer was sent to the server.
///
/// This exists because three coordinate systems meet at an error message and
/// none of them agree:
///
///   * PostgreSQL's PG_DIAG_STATEMENT_POSITION is **1-based**, counted in
///     **characters** (code points), and relative to the **statement it was
///     given** -- not to the editor buffer.
///   * Qt text editors address text as **0-based UTF-16 code units** into the
///     **whole buffer**. A character outside the Basic Multilingual Plane, an
///     emoji for instance, is two of those units.
///   * A human wants a line and a column.
///
/// Treating PostgreSQL's number as an editor offset puts the caret in the wrong
/// place for any query containing non-ASCII text, and progressively further
/// wrong the further into the statement the error is. This struct carries
/// exactly what is needed to convert between them.
struct QuerySourceSpan {
    /// Where the submitted text begins in the editor buffer, in UTF-16 units.
    int editorOffsetUtf16 = 0;

    /// Length of the submitted text in the buffer, in UTF-16 units.
    int editorLengthUtf16 = 0;

    /// Buffer line the submitted text starts on, 1-based. Supplied by the
    /// editor, which is the only thing that knows it, so that a reported line
    /// number refers to the user's document rather than to the fragment we
    /// happened to send.
    int editorFirstLineOneBased = 1;

    /// Exactly the text that was sent, after newline normalisation. Positions
    /// are counted against this and nothing else.
    QString submittedText;

    /// Converts a PostgreSQL statement position into editor coordinates.
    ///
    /// Returns nothing when the position is absent (0) or out of range, rather
    /// than clamping: a caret confidently placed in the wrong spot is worse
    /// than no caret.
    [[nodiscard]] std::optional<SourceLocation>
    locationFromPgPosition(int pgPositionOneBased) const;

    /// Normalises line endings the way submitted text must be normalised before
    /// sending, so that positions counted by the server line up with the text
    /// we kept. CRLF and lone CR both become LF.
    [[nodiscard]] static QString normalizeNewlines(const QString& text);
};

} // namespace bazashi::core
