// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/ResultExport.h"

namespace bazashi::db {
namespace {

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
/// alone: with `standard_conforming_strings` on -- the default since 9.1 --
/// they are ordinary characters, and escaping them would change the value.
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

} // namespace

const char* toString(ExportFormat format) noexcept {
    switch (format) {
    case ExportFormat::Csv:
        return "CSV";
    case ExportFormat::Json:
        return "JSON";
    case ExportFormat::SqlInsert:
        return "SQL";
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
                appendCsvField(out, m_columns.at(i).name, m_options.delimiter);
            }
            out += '\n';
        }
        break;
    case ExportFormat::Json:
        out += "[\n";
        break;
    case ExportFormat::SqlInsert:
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
        appendCsvField(out, value.text, m_options.delimiter);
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

bool ResultExporter::writeChunk(const ResultChunk& chunk) {
    QByteArray out;
    // Reserved once per chunk rather than grown per row: an export of a large
    // result reallocating on every row is the slow part.
    out.reserve(static_cast<qsizetype>(chunk.rowCount()) * 64);

    for (int row = 0; row < chunk.rowCount(); ++row) {
        switch (m_options.format) {
        case ExportFormat::Csv:
            writeCsvRow(out, chunk, row);
            break;
        case ExportFormat::Json:
            if (m_wroteAnyRow) {
                out += ",\n";
            }
            writeJsonRow(out, chunk, row);
            break;
        case ExportFormat::SqlInsert:
            writeSqlRow(out, chunk, row);
            break;
        }
        m_wroteAnyRow = true;
        ++m_rowsWritten;
    }
    return write(out);
}

bool ResultExporter::end() {
    QByteArray out;
    if (m_options.format == ExportFormat::Json) {
        out += m_wroteAnyRow ? "\n]\n" : "]\n";
    }
    return write(out);
}

} // namespace bazashi::db
