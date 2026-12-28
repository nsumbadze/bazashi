// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/ResultExport.h"

#include <QLocale>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>

#include "core/TextWidth.h"
#include "db/api/ColumnKind.h"

namespace bazashi::db {
namespace {

/// How Pretty writes NULL. The same as the text `<null>`, which is why Pretty
/// is the one format not meant to be read back.
constexpr QLatin1String kPrettyNull("<null>");

/// RFC 4180 quoting. A field is quoted when it contains the delimiter, a
/// quote, or a line break; quotes inside are doubled.
void appendCsvField(QByteArray& out, const QString& value, QChar delimiter) {
    const bool needsQuotes = value.contains(delimiter) || value.contains(QLatin1Char('"')) ||
                             value.contains(QLatin1Char('\n')) || value.contains(QLatin1Char('\r'));
    if (!needsQuotes) {
        out += value.toUtf8();
        return;
    }
    out += '"';
    for (const QChar c : value) {
        if (c == QLatin1Char('"')) {
            out += '"';
        }
        out += QString(c).toUtf8();
    }
    out += '"';
}

void appendJsonString(QByteArray& out, const QString& value) {
    out += '"';
    for (const QChar c : value) {
        switch (c.unicode()) {
        case u'"':
            out += "\\\"";
            break;
        case u'\\':
            out += "\\\\";
            break;
        case u'\n':
            out += "\\n";
            break;
        case u'\r':
            out += "\\r";
            break;
        case u'\t':
            out += "\\t";
            break;
        default:
            if (c.unicode() < 0x20) {
                // Control characters are not legal raw in a JSON string, and a
                // file containing one is a file no parser will read back.
                out += QStringLiteral("\\u%1")
                           .arg(static_cast<int>(c.unicode()), 4, 16, QLatin1Char('0'))
                           .toUtf8();
            } else {
                out += QString(c).toUtf8();
            }
        }
    }
    out += '"';
}

/// A single-quoted SQL literal with quotes doubled. Backslashes are left
/// alone: with `standard_conforming_strings` on -- which kSqlExportPreamble
/// sees to -- they are ordinary characters, and escaping them would change the
/// value.
void appendSqlLiteral(QByteArray& out, const QString& value) {
    out += '\'';
    for (const QChar c : value) {
        if (c == QLatin1Char('\'')) {
            out += '\'';
        }
        out += QString(c).toUtf8();
    }
    out += '\'';
}

/// Whether a character would break a text table: anything that moves the
/// cursor or starts a new line, and the bidirectional controls, which reorder
/// what follows them and would draw the borders in the wrong place.
bool breaksPrettyLayout(char16_t c) {
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x2028 || c == 0x2029 ||
           (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);
}

/// A value as Pretty shows it: one line, whatever was in it. Tabs and line
/// breaks become the escapes a reader recognises; anything else that would
/// break the layout becomes `\uXXXX`.
QString prettyText(const QString& value) {
    if (std::ranges::none_of(value, [](QChar c) { return breaksPrettyLayout(c.unicode()); })) {
        return value;
    }
    QString out;
    out.reserve(value.size() + 8);
    for (const QChar c : value) {
        switch (c.unicode()) {
        case u'\n':
            out += QLatin1String("\\n");
            break;
        case u'\r':
            out += QLatin1String("\\r");
            break;
        case u'\t':
            out += QLatin1String("\\t");
            break;
        default:
            if (breaksPrettyLayout(c.unicode())) {
                out += QStringLiteral("\\u%1").arg(
                    static_cast<int>(c.unicode()), 4, 16, QLatin1Char('0'));
            } else {
                out += c;
            }
        }
    }
    return out;
}

/// One cell, padded to the column's width in terminal columns.
void appendPrettyCell(QByteArray& out, const QString& text, qsizetype width, bool alignRight) {
    const qsizetype padding = std::max<qsizetype>(0, width - core::terminalWidth(text));
    out += "| ";
    if (alignRight) {
        out.append(padding, ' ');
    }
    out += text.toUtf8();
    if (!alignRight) {
        out.append(padding, ' ');
    }
    out += ' ';
}

} // namespace

QString guardFormula(const QString& text) {
    if (text.isEmpty() || !QStringView(u"=+-@\t\r").contains(text.front())) {
        return text;
    }
    // Digits, one point, an exponent, and nothing else: `-1+cmd|...` is a
    // formula that starts like a number.
    static const QRegularExpression number(
        QStringLiteral("\\A[+-](?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?\\z"));
    if (number.match(text).hasMatch()) {
        return text;
    }
    return QLatin1Char('\'') + text;
}

const char* toString(ExportFormat format) noexcept {
    switch (format) {
    case ExportFormat::Csv:
        return "CSV";
    case ExportFormat::Json:
        return "JSON";
    case ExportFormat::SqlInsert:
        return "SQL";
    case ExportFormat::Pretty:
        return "Text";
    }
    return "CSV";
}

const char* fileExtension(ExportFormat format) noexcept {
    switch (format) {
    case ExportFormat::Csv:
        return "csv";
    case ExportFormat::Json:
        return "json";
    case ExportFormat::SqlInsert:
        return "sql";
    case ExportFormat::Pretty:
        return "txt";
    }
    return "csv";
}

ResultExporter::ResultExporter(QIODevice& device, QList<ColumnMeta> columns, ExportOptions options)
    : m_device(device),
      m_columns(std::move(columns)),
      m_options(std::move(options)) {
    // The chosen columns are resolved once, into a list of chunk indexes, and
    // every writer below reads through it. Narrowing m_columns and leaving the
    // writers to iterate it would have them read the wrong cells: the chunk
    // still has every column, and position 1 of the output is not position 1
    // of the row.
    if (m_options.columns.isEmpty()) {
        m_sources.reserve(m_columns.size());
        for (int index = 0; index < m_columns.size(); ++index) {
            m_sources.append(index);
        }
        return;
    }

    QList<ColumnMeta> chosen;
    for (const int index : m_options.columns) {
        if (index >= 0 && index < m_columns.size()) {
            chosen.append(m_columns.at(index));
            m_sources.append(index);
        }
    }
    m_columns = chosen;
}

QString ResultExporter::prettyTooLargeError() {
    return QStringLiteral("The result is too large for Pretty, which holds every row to measure "
                          "the columns and stops at %1 rows. Use CSV for a result this size.")
        .arg(QLocale().toString(static_cast<qulonglong>(kPrettyMaxRows)));
}

bool ResultExporter::write(const QByteArray& bytes) {
    if (bytes.isEmpty()) {
        return true;
    }
    const qint64 written = m_device.write(bytes);
    if (written != bytes.size()) {
        // A short write is a full disk or a closed pipe. Reporting it is the
        // difference between a truncated export and a failed one.
        m_error = m_device.errorString().isEmpty()
                      ? QStringLiteral("could not write the whole file")
                      : m_device.errorString();
        return false;
    }
    return true;
}

bool ResultExporter::begin() {
    QByteArray out;
    switch (m_options.format) {
    case ExportFormat::Csv:
        if (m_options.includeHeader) {
            for (int i = 0; i < m_columns.size(); ++i) {
                if (i > 0) {
                    out += m_options.delimiter.toLatin1();
                }
                const QString& name = m_columns.at(i).name;
                appendCsvField(
                    out, m_options.guardFormulas ? guardFormula(name) : name, m_options.delimiter);
            }
            out += '\n';
        }
        break;
    case ExportFormat::Json:
        out += "[\n";
        break;
    case ExportFormat::SqlInsert:
        out += kSqlExportPreamble;
        out += '\n';
        break;
    case ExportFormat::Pretty:
        break;
    }
    return write(out);
}

void ResultExporter::writeCsvRow(QByteArray& out, const ResultChunk& chunk, int row) const {
    for (int column = 0; column < m_columns.size(); ++column) {
        if (column > 0) {
            out += m_options.delimiter.toLatin1();
        }
        const CellValue value = chunk.value(row, m_sources.at(column));
        // NULL is an empty *unquoted* field and the empty string is `""`,
        // which is how PostgreSQL's own COPY CSV tells them apart. Without
        // that distinction the file cannot be imported back faithfully.
        if (value.isNull) {
            continue;
        }
        if (value.text.isEmpty()) {
            out += "\"\"";
            continue;
        }
        appendCsvField(out,
                       m_options.guardFormulas ? guardFormula(value.text) : value.text,
                       m_options.delimiter);
    }
    out += '\n';
}

void ResultExporter::writeJsonRow(QByteArray& out, const ResultChunk& chunk, int row) const {
    out += "  {";
    for (int column = 0; column < m_columns.size(); ++column) {
        if (column > 0) {
            out += ", ";
        }
        appendJsonString(out, m_columns.at(column).name);
        out += ": ";
        const CellValue value = chunk.value(row, m_sources.at(column));
        if (value.isNull) {
            out += "null";
        } else {
            // Every value is a string, including numbers. We know the type
            // OID, not whether the consumer wants a JSON number, and quietly
            // reinterpreting a numeric(38) as a double would lose digits.
            appendJsonString(out, value.text);
        }
    }
    out += '}';
}

void ResultExporter::writeSqlRow(QByteArray& out, const ResultChunk& chunk, int row) const {
    out += "INSERT INTO ";
    out += m_options.qualifiedTable.toUtf8();
    out += " (";
    for (int column = 0; column < m_columns.size(); ++column) {
        if (column > 0) {
            out += ", ";
        }
        out += '"';
        out += QString(m_columns.at(column).name)
                   .replace(QLatin1Char('"'), QLatin1String("\"\""))
                   .toUtf8();
        out += '"';
    }
    out += ") VALUES (";
    for (int column = 0; column < m_columns.size(); ++column) {
        if (column > 0) {
            out += ", ";
        }
        const CellValue value = chunk.value(row, m_sources.at(column));
        if (value.isNull) {
            out += "NULL";
        } else {
            appendSqlLiteral(out, value.text);
        }
    }
    out += ");\n";
}

bool ResultExporter::writeChunk(const ResultChunkPtr& chunk) {
    if (chunk == nullptr || chunk->rowCount() == 0) {
        return true;
    }

    if (m_options.format == ExportFormat::Pretty) {
        if (m_rowsWritten + static_cast<quint64>(chunk->rowCount()) > kPrettyMaxRows) {
            // Let go of what is held now, not when the caller gets round to
            // destroying the exporter: the point of stopping is the memory.
            m_held.clear();
            m_error = prettyTooLargeError();
            return false;
        }
        m_held.push_back(chunk);
        m_rowsWritten += static_cast<quint64>(chunk->rowCount());
        return true;
    }

    QByteArray out;
    // Reserved once per chunk rather than grown per row: an export of a large
    // result reallocating on every row is the slow part.
    out.reserve(static_cast<qsizetype>(chunk->rowCount()) * 64);

    for (int row = 0; row < chunk->rowCount(); ++row) {
        switch (m_options.format) {
        case ExportFormat::Csv:
            writeCsvRow(out, *chunk, row);
            break;
        case ExportFormat::Json:
            if (m_wroteAnyRow) {
                out += ",\n";
            }
            writeJsonRow(out, *chunk, row);
            break;
        case ExportFormat::SqlInsert:
            writeSqlRow(out, *chunk, row);
            break;
        case ExportFormat::Pretty:
            break;
        }
        m_wroteAnyRow = true;
        ++m_rowsWritten;
    }
    return write(out);
}

bool ResultExporter::writePretty() {
    const auto count = m_columns.size();
    if (count == 0) {
        m_held.clear();
        return true;
    }

    // Two passes over the held rows: one to measure, one to write. Decoding a
    // cell twice is cheaper than keeping every decoded value between them.
    QStringList headers;
    QList<qsizetype> widths;
    QList<bool> alignRight;
    headers.reserve(count);
    widths.reserve(count);
    alignRight.reserve(count);
    for (const ColumnMeta& column : m_columns) {
        headers.append(prettyText(column.name));
        widths.append(core::terminalWidth(headers.back()));
        alignRight.append(columnKind(column.typeOid) == ColumnKind::Number);
    }

    const auto cellText = [this](const ResultChunk& chunk, int row, qsizetype column) {
        const CellValue value = chunk.value(row, m_sources.at(column));
        return value.isNull ? QString(kPrettyNull) : prettyText(value.text);
    };

    for (const ResultChunkPtr& chunk : m_held) {
        for (int row = 0; row < chunk->rowCount(); ++row) {
            for (qsizetype column = 0; column < count; ++column) {
                widths[column] =
                    std::max(widths.at(column), core::terminalWidth(cellText(*chunk, row, column)));
            }
        }
    }

    QByteArray border("+");
    for (const qsizetype width : widths) {
        border.append(width + 2, '-');
        border += '+';
    }
    border += '\n';

    QByteArray out = border;
    for (qsizetype column = 0; column < count; ++column) {
        // Names are left-aligned over every column, the way the mysql client
        // and DataGrip both do it; only the values line up on the right.
        appendPrettyCell(out, headers.at(column), widths.at(column), false);
    }
    out += "|\n";
    out += border;
    if (!write(out)) {
        return false;
    }

    for (const ResultChunkPtr& chunk : m_held) {
        out.clear();
        out.reserve(static_cast<qsizetype>(chunk->rowCount()) * border.size());
        for (int row = 0; row < chunk->rowCount(); ++row) {
            for (qsizetype column = 0; column < count; ++column) {
                appendPrettyCell(
                    out, cellText(*chunk, row, column), widths.at(column), alignRight.at(column));
            }
            out += "|\n";
        }
        if (!write(out)) {
            return false;
        }
    }
    m_held.clear();
    return write(border);
}

bool ResultExporter::end() {
    if (m_options.format == ExportFormat::Pretty) {
        return writePretty();
    }
    QByteArray out;
    if (m_options.format == ExportFormat::Json) {
        out += m_wroteAnyRow ? "\n]\n" : "]\n";
    }
    return write(out);
}

} // namespace bazashi::db
