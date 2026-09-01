// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/CsvImportSource.h"

#include <QCoreApplication>
#include <QFile>

#include <algorithm>
#include <ranges>
#include <utility>

namespace bazashi::app {
namespace {

QString tr(const char* text) {
    return QCoreApplication::translate("CsvImport", text);
}

} // namespace

CsvPreview previewCsv(const QString& path, char delimiter, bool hasHeader, int maxRows) {
    CsvPreview preview;

    auto file = std::make_unique<QFile>(path);
    if (!file->open(QIODevice::ReadOnly)) {
        preview.error = file->errorString();
        return preview;
    }

    core::CsvReader reader(*file, delimiter);
    core::CsvRow row;

    if (hasHeader) {
        if (!reader.next(row)) {
            preview.error =
                reader.hasError() ? reader.error() : tr("The file has no rows to import.");
            return preview;
        }
        preview.width = static_cast<int>(row.fields.size());
        for (const auto& field : row.fields) {
            preview.header.append(field.value_or(QString()));
        }
    }

    while (preview.rows.size() < maxRows && reader.next(row)) {
        if (preview.width == 0) {
            preview.width = static_cast<int>(row.fields.size());
        }
        preview.rows.append(row);
    }
    if (reader.hasError()) {
        preview.error = reader.error();
    }
    return preview;
}

CsvImportSource::CsvImportSource(std::unique_ptr<QIODevice> device,
                                 char delimiter,
                                 bool hasHeader,
                                 QList<int> sourceColumns)
    : m_device(std::move(device)),
      m_reader(*m_device, delimiter),
      m_hasHeader(hasHeader),
      m_sourceColumns(std::move(sourceColumns)) {
    if (m_reader.hasError()) {
        m_error = m_reader.error();
    }
    if (m_sourceColumns.isEmpty()) {
        m_error = tr("No column was mapped, so there is nothing to import.");
    }
    if (std::ranges::any_of(m_sourceColumns, [](int index) { return index < 0; })) {
        m_error = tr("A target column has no source column.");
    }
}

bool CsvImportSource::readHeaderIfNeeded() {
    if (m_headerConsumed || !m_hasHeader) {
        m_headerConsumed = true;
        return true;
    }
    m_headerConsumed = true;

    core::CsvRow header;
    if (!m_reader.next(header)) {
        if (m_reader.hasError()) {
            m_error = m_reader.error();
            return false;
        }
        // No header and no rows. Not an error: an empty import commits an
        // empty transaction and says so.
        return true;
    }
    m_width = static_cast<int>(header.fields.size());
    return true;
}

bool CsvImportSource::nextBatch(int max, QList<db::ImportRow>& rows) {
    rows.clear();
    if (!m_error.isEmpty()) {
        return false;
    }
    if (!readHeaderIfNeeded()) {
        return false;
    }

    core::CsvRow record;
    while (rows.size() < max && m_reader.next(record)) {
        const int width = static_cast<int>(record.fields.size());
        if (m_width < 0) {
            m_width = width;
        }
        if (width != m_width) {
            // The failure this check exists for: a row one field short does
            // not write one NULL, it writes every value after the gap into the
            // wrong column, and the table looks perfectly reasonable after.
            m_error = tr("Line %1 has %2 fields; every other line has %3.")
                          .arg(record.line)
                          .arg(width)
                          .arg(m_width);
            rows.clear();
            return false;
        }

        db::ImportRow row;
        row.reserve(m_sourceColumns.size());
        for (int index : m_sourceColumns) {
            if (index >= width) {
                m_error = tr("Line %1 has no field %2.").arg(record.line).arg(index + 1);
                rows.clear();
                return false;
            }
            row.append(record.fields.at(index));
        }
        rows.append(std::move(row));
        ++m_rowsRead;
    }

    if (m_reader.hasError()) {
        m_error = m_reader.error();
        rows.clear();
        return false;
    }
    return true;
}

} // namespace bazashi::app
