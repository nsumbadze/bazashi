// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ExportRunner.h"

#include <QBuffer>
#include <QFileDevice>
#include <QSaveFile>

#include <algorithm>
#include <ranges>

#include "app/Connection.h"
#include "ui/ResultTableModel.h"

namespace bazashi::ui {
namespace {

/// Every chunk the model holds, through one exporter, begin to end. Shared by
/// the file and the clipboard so the two cannot drift apart.
bool writeModel(db::ResultExporter& exporter, const ResultTableModel& model) {
    if (!exporter.begin()) {
        return false;
    }
    for (const db::ResultChunkPtr& chunk : model.chunks()) {
        if (!exporter.writeChunk(chunk)) {
            return false;
        }
    }
    return exporter.end();
}

/// A value as one cell of tab-separated text. The separators inside it are
/// written as Pretty writes them: a tab would move the rest of the value into
/// the next cell, and a line break would start a row with it.
QString tsvCell(const QString& value) {
    QString cell = db::guardFormula(value);
    cell.replace(QLatin1Char('\t'), QLatin1String("\\t"));
    cell.replace(QLatin1Char('\n'), QLatin1String("\\n"));
    cell.replace(QLatin1Char('\r'), QLatin1String("\\r"));
    return cell;
}

} // namespace

QString copySelection(const ResultTableModel& model,
                      const QModelIndexList& selected,
                      const QString& qualifiedTable,
                      bool includeHeader) {
    if (selected.isEmpty()) {
        return {};
    }

    // Sorted into reading order. A selection arrives in the order the user
    // built it, so pasting an unsorted one produces rows in whatever sequence
    // they happened to shift-click.
    QList<QModelIndex> ordered = selected;
    std::ranges::sort(ordered, [](const QModelIndex& a, const QModelIndex& b) {
        return a.row() != b.row() ? a.row() < b.row() : a.column() < b.column();
    });

    QList<int> columns;
    for (const QModelIndex& index : ordered) {
        if (!columns.contains(index.column())) {
            columns.append(index.column());
        }
    }
    std::ranges::sort(columns);

    QStringList names;
    for (const int column : columns) {
        names.append(column < model.columns().size() ? model.columns().at(column).name
                                                     : QString::number(column));
    }

    QStringList lines;
    if (qualifiedTable.isEmpty() && includeHeader) {
        QStringList headers;
        for (const QString& name : names) {
            headers.append(tsvCell(name));
        }
        lines.append(headers.join(QLatin1Char('\t')));
    }
    if (!qualifiedTable.isEmpty()) {
        lines.append(QLatin1String(db::kSqlExportPreamble));
    }

    int currentRow = -1;
    qsizetype nextColumn = 0;
    QStringList cells;
    const auto flush = [&] {
        if (cells.isEmpty()) {
            return;
        }
        if (qualifiedTable.isEmpty()) {
            // Tab-separated for the clipboard, not comma: this is going into a
            // spreadsheet or another grid, and both split on tabs.
            while (cells.size() < columns.size()) {
                cells.append(QString());
            }
            lines.append(cells.join(QLatin1Char('\t')));
        } else {
            QStringList quotedNames;
            for (const QString& name : names) {
                QString escaped = name;
                escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
                quotedNames.append(QLatin1Char('"') + escaped + QLatin1Char('"'));
            }
            lines.append(QStringLiteral("INSERT INTO %1 (%2) VALUES (%3);")
                             .arg(qualifiedTable,
                                  quotedNames.join(QStringLiteral(", ")),
                                  cells.join(QStringLiteral(", "))));
        }
        cells.clear();
        nextColumn = 0;
    };

    for (const QModelIndex& index : ordered) {
        if (index.row() != currentRow) {
            flush();
            currentRow = index.row();
        }
        const bool isNull = index.data(ResultTableModel::kIsNullRole).toBool();
        const QString text = index.data(Qt::DisplayRole).toString();

        if (qualifiedTable.isEmpty()) {
            // NULL copies as nothing, the way it exports: the word would paste
            // into the next grid as four characters of text.
            // Keep sparse selections aligned with their column headers.
            while (nextColumn < columns.size() && columns.at(nextColumn) < index.column()) {
                cells.append(QString());
                ++nextColumn;
            }
            if (isNull) {
                cells.append(QString());
            } else if (ordered.size() > 1 || includeHeader) {
                cells.append(tsvCell(text));
            } else {
                // One cell on its own is a value, not a table: "Copy value"
                // hands over what is in it, line breaks and all.
                cells.append(text);
            }
            ++nextColumn;
            continue;
        }
        if (isNull) {
            cells.append(QStringLiteral("NULL"));
            continue;
        }
        QString escaped = text;
        // Doubled, not backslash-escaped: with standard_conforming_strings on,
        // as the first line sets it, a backslash is an ordinary character.
        escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
        cells.append(QLatin1Char('\'') + escaped + QLatin1Char('\''));
    }
    flush();

    return lines.join(QLatin1Char('\n'));
}

QString quoteTableIdentifier(const QString& typed) {
    QString trimmed = typed.trimmed();
    if (trimmed.isEmpty() || trimmed.contains(QLatin1Char('"'))) {
        return trimmed;
    }

    QStringList quoted;
    quoted.reserve(2);
    for (const QString& part : trimmed.split(QLatin1Char('.'))) {
        QString escaped = part;
        escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        quoted.append(QLatin1Char('"') + escaped + QLatin1Char('"'));
    }
    return quoted.join(QLatin1Char('.'));
}

db::ResultLimits wholeTableLimits(const db::ExportOptions& options) {
    if (options.format != db::ExportFormat::Pretty) {
        return db::ResultLimits::streaming();
    }
    db::ResultLimits limits;
    limits.maxRows = db::ResultExporter::kPrettyMaxRows + 1;
    return limits;
}

StreamingExport::StreamingExport(app::Connection& connection,
                                 quint64 executionId,
                                 const QString& path,
                                 db::ExportOptions options,
                                 QObject* parent)
    : StreamingExport(
          connection, executionId, std::make_unique<QSaveFile>(path), std::move(options), parent) {}

StreamingExport::StreamingExport(app::Connection& connection,
                                 quint64 executionId,
                                 std::unique_ptr<QSaveFile> file,
                                 db::ExportOptions options,
                                 QObject* parent)
    : QObject(parent),
      m_executionId(executionId),
      m_path(file->fileName()),
      m_options(std::move(options)),
      m_file(std::move(file)) {
    connect(&connection, &app::Connection::resultStarted, this, &StreamingExport::onStarted);
    connect(&connection, &app::Connection::rowsChunk, this, &StreamingExport::onChunk);
    connect(&connection, &app::Connection::resultFinished, this, &StreamingExport::onFinished);
}

void StreamingExport::fail(const QString& message) {
    if (m_done) {
        return;
    }
    m_done = true;
    m_exporter = nullptr;
    if (m_file != nullptr) {
        // Nothing half-written is left behind: QSaveFile only replaces the
        // target on commit.
        m_file->cancelWriting();
        m_file = nullptr;
    }
    emit failed(message);
    deleteLater();
}

void StreamingExport::onStarted(quint64 executionId, const QList<db::ColumnMeta>& columns) {
    if (executionId != m_executionId || m_done) {
        return;
    }

    m_file->setDirectWriteFallback(false);
    if (!m_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString reason = m_file->errorString();
        m_file = nullptr;
        fail(reason);
        return;
    }

    // QSaveFile inherits an existing destination's permissions. Narrow the
    // temporary file before writing even the header, not after publishing it.
    if (!m_file->setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        fail(tr("The export file could not be restricted to you alone: %1")
                 .arg(m_file->errorString()));
        return;
    }

    m_exporter = std::make_unique<db::ResultExporter>(*m_file, columns, m_options);
    if (!m_exporter->begin()) {
        fail(m_exporter->error());
    }
}

void StreamingExport::onChunk(quint64 executionId, const db::ResultChunkPtr& chunk) {
    if (executionId != m_executionId || m_done || m_exporter == nullptr) {
        return;
    }
    if (!m_exporter->writeChunk(chunk)) {
        fail(m_exporter->error());
        return;
    }
    emit progress(m_exporter->rowsWritten());
}

void StreamingExport::onFinished(quint64 executionId, const db::CommandSummary& summary) {
    if (executionId != m_executionId || m_done) {
        return;
    }
    if (summary.error.isError()) {
        // Pretty reads under a memory limit, and the session's words for
        // reaching it suggest a whole-table export -- which is what this is.
        if (m_options.format == db::ExportFormat::Pretty &&
            summary.error.kind() == core::ErrorKind::ResourceLimit) {
            fail(db::ResultExporter::prettyTooLargeError());
            return;
        }
        // Rows may already have been written. They are not kept: half a table
        // in a file called after the whole one is worse than no file.
        fail(summary.error.toDisplayString());
        return;
    }
    if (summary.state != db::ResultState::Complete) {
        fail(tr("The result did not finish. Run the export again to write the complete result."));
        return;
    }
    if (m_exporter == nullptr) {
        fail(QObject::tr("The server returned no result to export."));
        return;
    }
    if (!m_exporter->end()) {
        fail(m_exporter->error());
        return;
    }

    const quint64 rows = m_exporter->rowsWritten();
    m_exporter = nullptr;
    if (!m_file->commit()) {
        const QString reason = m_file->errorString();
        m_file = nullptr;
        fail(reason);
        return;
    }
    m_file = nullptr;

    m_done = true;
    emit finished(rows, m_path);
    deleteLater();
}

ExportOutcome
exportResult(const ResultTableModel& model, const QString& path, const db::ExportOptions& options) {
    QSaveFile file(path);
    return exportResult(model, file, options);
}

ExportOutcome
exportResult(const ResultTableModel& model, QSaveFile& file, const db::ExportOptions& options) {
    ExportOutcome outcome;

    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        outcome.error = file.errorString();
        return outcome;
    }

    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        outcome.error = QObject::tr("The export file could not be restricted to you alone: %1")
                            .arg(file.errorString());
        file.cancelWriting();
        return outcome;
    }

    db::ResultExporter exporter(file, model.columns(), options);
    const auto fail = [&](QSaveFile& target) {
        outcome.error = exporter.error().isEmpty() ? target.errorString() : exporter.error();
        target.cancelWriting();
        return outcome;
    };

    if (!writeModel(exporter, model)) {
        return fail(file);
    }

    if (!file.commit()) {
        outcome.error = file.errorString();
        return outcome;
    }

    outcome.ok = true;
    outcome.rows = exporter.rowsWritten();
    return outcome;
}

TextExport exportResultToText(const ResultTableModel& model, const db::ExportOptions& options) {
    TextExport outcome;
    QBuffer buffer;
    if (!buffer.open(QIODevice::WriteOnly)) {
        outcome.error = buffer.errorString();
        return outcome;
    }
    db::ResultExporter exporter(buffer, model.columns(), options);
    if (!writeModel(exporter, model)) {
        outcome.error = exporter.error().isEmpty() ? buffer.errorString() : exporter.error();
        return outcome;
    }
    outcome.ok = true;
    outcome.rows = exporter.rowsWritten();
    outcome.text = QString::fromUtf8(buffer.data());
    return outcome;
}

} // namespace bazashi::ui
