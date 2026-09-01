// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QIODevice>
#include <QList>
#include <QString>

#include <cstdint>

#include "db/api/ResultChunk.h"

namespace bazashi::db {

enum class ExportFormat : std::uint8_t {
    Csv,
    Json,
    SqlInsert,
};

[[nodiscard]] const char* toString(ExportFormat format) noexcept;
/// The extension a file of this format should have, without the dot.
[[nodiscard]] const char* fileExtension(ExportFormat format) noexcept;

struct ExportOptions {
    ExportFormat format = ExportFormat::Csv;
    /// CSV only. Tab is the other common choice.
    QChar delimiter = QLatin1Char(',');
    bool includeHeader = true;
    /// SQL only: the table the INSERTs name, already quoted by the adapter.
    QString qualifiedTable;

    /// Which columns to write, by index into the result. Empty means all of
    /// them, which is what almost every export wants; a subset is for the case
    /// where the grid is showing forty columns and the user needs three.
    QList<int> columns;
};

/// Writes a result to a file, a chunk at a time.
///
/// Streaming rather than building a string: a 200 000-row export that
/// materialises before it writes is one that fails on the results most worth
/// exporting. Chunks go out as they arrive and nothing accumulates.
///
/// NULL and the empty string stay distinguishable in every format, because an
/// export that conflates them is one you cannot import back.
class ResultExporter {
public:
    ResultExporter(QIODevice& device, QList<ColumnMeta> columns, ExportOptions options);

    [[nodiscard]] bool begin();
    [[nodiscard]] bool writeChunk(const ResultChunk& chunk);
    [[nodiscard]] bool end();

    [[nodiscard]] QString error() const { return m_error; }
    [[nodiscard]] quint64 rowsWritten() const noexcept { return m_rowsWritten; }

private:
    [[nodiscard]] bool write(const QByteArray& bytes);
    void writeCsvRow(QByteArray& out, const ResultChunk& chunk, int row) const;
    void writeJsonRow(QByteArray& out, const ResultChunk& chunk, int row) const;
    void writeSqlRow(QByteArray& out, const ResultChunk& chunk, int row) const;

    QIODevice& m_device;
    QList<ColumnMeta> m_columns;
    /// Chunk column index for each output column. See the constructor.
    QList<int> m_sources;
    ExportOptions m_options;
    QString m_error;
    quint64 m_rowsWritten = 0;
    bool m_wroteAnyRow = false;
};

} // namespace bazashi::db
