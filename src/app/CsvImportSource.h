// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QIODevice>
#include <QString>
#include <QStringList>

#include <memory>

#include "core/csv/CsvReader.h"
#include "db/api/RowImport.h"

namespace bazashi::app {

/// The first few records of a file, for the mapping dialog.
struct CsvPreview {
    /// The header row, or empty when the file was read without one.
    QStringList header;
    QList<core::CsvRow> rows;
    /// Fields per record, taken from the first one. Everything after it has to
    /// match, or the file is ragged and rows would land in the wrong columns.
    int width = 0;
    QString error;
};

/// Reads the top of a CSV file so the user can map its columns before
/// committing to anything.
[[nodiscard]] CsvPreview
previewCsv(const QString& path, char delimiter, bool hasHeader, int maxRows);

/// Feeds a CSV file into an import, a batch at a time.
///
/// Owns the file: the import outlives the dialog that started it, and a device
/// that closed underneath a half-finished transaction would fail in the middle
/// of writing rather than before it started.
///
/// Every record must have exactly as many fields as the first one. A ragged
/// file is refused by line number rather than padded or truncated, because a
/// row that is one field short does not write one NULL -- it writes every
/// value after the gap into the wrong column, and the result looks fine.
class CsvImportSource final : public db::ImportSource {
public:
    /// `sourceColumns` gives, for each target column in order, the index of
    /// the field that fills it.
    CsvImportSource(std::unique_ptr<QIODevice> device,
                    char delimiter,
                    bool hasHeader,
                    QList<int> sourceColumns);

    [[nodiscard]] bool nextBatch(int max, QList<db::ImportRow>& rows) override;
    [[nodiscard]] QString error() const override { return m_error; }

    /// Records read so far, header excluded.
    [[nodiscard]] qint64 rowsRead() const noexcept { return m_rowsRead; }

private:
    [[nodiscard]] bool readHeaderIfNeeded();

    std::unique_ptr<QIODevice> m_device;
    core::CsvReader m_reader;
    bool m_hasHeader;
    bool m_headerConsumed = false;
    QList<int> m_sourceColumns;
    int m_width = -1;
    qint64 m_rowsRead = 0;
    QString m_error;
};

} // namespace bazashi::app
