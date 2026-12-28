// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QIODevice>
#include <QList>
#include <QString>

#include <cstdint>
#include <vector>

#include "db/api/ResultChunk.h"

namespace bazashi::db {

enum class ExportFormat : std::uint8_t {
    Csv,
    Json,
    SqlInsert,
    /// A bordered text table, for reading and pasting into a chat or a
    /// ticket. The one format not meant to be imported back: see below.
    Pretty,
};

[[nodiscard]] const char* toString(ExportFormat format) noexcept;
/// The extension a file of this format should have, without the dot.
[[nodiscard]] const char* fileExtension(ExportFormat format) noexcept;

struct ExportOptions {
    ExportFormat format = ExportFormat::Csv;
    /// CSV only. Tab is the other common choice.
    QChar delimiter = QLatin1Char(',');
    /// CSV only. Pretty always has its header: a table without one is a grid
    /// of values nobody can name.
    bool includeHeader = true;
    /// SQL only: the table the INSERTs name, already quoted by the adapter.
    QString qualifiedTable;

    /// Which columns to write, by index into the result. Empty means all of
    /// them, which is what almost every export wants; a subset is for the case
    /// where the grid is showing forty columns and the user needs three.
    QList<int> columns;

    /// CSV only: write a cell a spreadsheet would run as a formula with a
    /// quote in front of it. See guardFormula. Off, the file holds exactly the
    /// values, which is what importing it back wants.
    bool guardFormulas = true;
};

/// `text`, with a single quote in front when a spreadsheet would take it for a
/// formula: when it starts with `=`, `+`, `-`, `@`, a tab or a carriage
/// return. The values in a table are often written by people who are not
/// the one opening the file, and `=HYPERLINK(...)` sends them the row next to it.
///
/// A plain number is left alone. `-5` is not a formula anywhere, and quoting
/// it would turn every negative number of an export into text.
[[nodiscard]] QString guardFormula(const QString& text);

/// First in every SQL export. A literal here has its backslashes as they are,
/// and a server or a role with this off would read `\'` as a quote and the
/// rest of the value as SQL.
inline constexpr char kSqlExportPreamble[] = "SET standard_conforming_strings = on;";

/// Writes a result to a file, a chunk at a time.
///
/// Streaming rather than building a string: a 200 000-row export that
/// materialises before it writes is one that fails on the results most worth
/// exporting. Chunks go out as they arrive and nothing accumulates.
///
/// Except in Pretty, which cannot stream: a column is as wide as its widest
/// value, so the first border needs every row. Pretty keeps the chunk
/// *pointers* -- chunks are shared and immutable, so for rows the grid already
/// holds that costs nothing -- writes the table in end(), and refuses a result
/// of more than kPrettyMaxRows rows rather than holding all of it.
///
/// NULL and the empty string stay distinguishable in CSV, JSON and SQL,
/// because an export that conflates them is one you cannot import back.
/// Pretty is for reading and gives that up: NULL is written `<null>`, which is
/// also what the text `<null>` looks like, and line breaks and tabs inside a
/// value are written as `\n`, `\r` and `\t` so that one row is one line.
/// Nothing should parse a Pretty file.
class ResultExporter {
public:
    ResultExporter(QIODevice& device, QList<ColumnMeta> columns, ExportOptions options);

    /// The most rows a Pretty export holds. Past this it fails, saying to use
    /// CSV, rather than keeping a whole table re-read from the server in
    /// memory. A text table this long is not being read by a person anyway.
    static constexpr quint64 kPrettyMaxRows = 100000;

    /// What a Pretty export says when the result is over kPrettyMaxRows, or
    /// over the session's result memory limit on the way there.
    [[nodiscard]] static QString prettyTooLargeError();

    [[nodiscard]] bool begin();
    /// A pointer rather than a reference, because Pretty keeps it until end().
    [[nodiscard]] bool writeChunk(const ResultChunkPtr& chunk);
    [[nodiscard]] bool end();

    [[nodiscard]] QString error() const { return m_error; }
    [[nodiscard]] quint64 rowsWritten() const noexcept { return m_rowsWritten; }

private:
    [[nodiscard]] bool write(const QByteArray& bytes);
    void writeCsvRow(QByteArray& out, const ResultChunk& chunk, int row) const;
    void writeJsonRow(QByteArray& out, const ResultChunk& chunk, int row) const;
    void writeSqlRow(QByteArray& out, const ResultChunk& chunk, int row) const;
    [[nodiscard]] bool writePretty();

    QIODevice& m_device;
    QList<ColumnMeta> m_columns;
    /// Chunk column index for each output column. See the constructor.
    QList<int> m_sources;
    ExportOptions m_options;
    QString m_error;
    quint64 m_rowsWritten = 0;
    bool m_wroteAnyRow = false;
    /// Pretty only: every chunk, held until end() knows the column widths.
    std::vector<ResultChunkPtr> m_held;
};

} // namespace bazashi::db
