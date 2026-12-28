// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace bazashi::app {

/// How a file looked on disk, so that saving it changes the SQL and nothing
/// else. An editor hands back "\n" line breaks and no byte-order mark; writing
/// that over a CRLF file would turn a one-word edit into a diff of every line.
struct SqlFileFormat {
    bool byteOrderMark = false;
    bool crlf = false;
};

/// What opening a file found.
struct SqlFileRead {
    QString text;
    SqlFileFormat format;
    qint64 bytes = 0;
    /// Empty on success; otherwise a sentence naming what was wrong.
    QString error;

    [[nodiscard]] bool ok() const noexcept { return error.isEmpty(); }
};

/// Reading and writing the editor's .sql files.
///
/// Two sizes matter. Past kLargeBytes the editor opens the file without the
/// highlighter and completion, which re-scan the document as it changes. Past
/// kMaxEditorBytes it is not opened in the editor at all: a plain-text widget
/// holding hundreds of megabytes is a frozen window, and such a file is one to
/// run with Run SQL file, which streams it.
class SqlFile {
public:
    static constexpr qint64 kLargeBytes = 2LL * 1024 * 1024;
    static constexpr qint64 kMaxEditorBytes = 32LL * 1024 * 1024;

    [[nodiscard]] static bool isLarge(qint64 bytes) noexcept { return bytes > kLargeBytes; }

    /// Reads a UTF-8 file. Refuses anything but a regular file, one too large
    /// for the editor -- never reading more than that -- and one that is not valid UTF-8 rather
    /// than showing replacement characters that a later save would write back as the file's
    /// content.
    [[nodiscard]] static SqlFileRead read(const QString& path);

    /// Writes `text` through QSaveFile, in `format`: a failed write leaves the
    /// previous file intact. An existing file keeps its permissions; a new one
    /// is created readable by its owner only, since saved SQL can hold data.
    /// Returns an empty string on success, otherwise what went wrong.
    [[nodiscard]] static QString
    write(const QString& path, const QString& text, const SqlFileFormat& format);
};

} // namespace bazashi::app
