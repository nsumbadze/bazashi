// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ExportRunner.h"

#include <QFile>
#include <QFileDevice>
#include <QSaveFile>

#include "app/Connection.h"
#include "ui/ResultTableModel.h"

namespace bazashi::ui {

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

StreamingExport::StreamingExport(app::Connection& connection,
                                 quint64 executionId,
                                 QString path,
                                 db::ExportOptions options,
                                 QObject* parent)
    : QObject(parent),
      m_executionId(executionId),
      m_path(std::move(path)),
      m_options(std::move(options)) {
    connect(&connection, &app::Connection::resultStarted, this, &StreamingExport::onStarted);
    connect(&connection, &app::Connection::rowsChunk, this, &StreamingExport::onChunk);
    connect(&connection, &app::Connection::resultFinished, this, &StreamingExport::onFinished);
}

void StreamingExport::fail(const QString& message) {
    if (m_file != nullptr) {
        // Nothing half-written is left behind: QSaveFile only replaces the
        // target on commit.
        m_file->cancelWriting();
        m_file = nullptr;
    }
    m_exporter = nullptr;
    emit failed(message);
    deleteLater();
}

void StreamingExport::onStarted(quint64 executionId, const QList<db::ColumnMeta>& columns) {
    if (executionId != m_executionId) {
        return;
    }

    m_file = std::make_unique<QSaveFile>(m_path);
    if (!m_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString reason = m_file->errorString();
        m_file = nullptr;
        fail(reason);
        return;
    }

    m_exporter = std::make_unique<db::ResultExporter>(*m_file, columns, m_options);
    if (!m_exporter->begin()) {
        fail(m_exporter->error());
    }
}

void StreamingExport::onChunk(quint64 executionId, const db::ResultChunkPtr& chunk) {
    if (executionId != m_executionId || m_exporter == nullptr) {
        return;
    }
    if (!m_exporter->writeChunk(*chunk)) {
        fail(m_exporter->error());
        return;
    }
    emit progress(m_exporter->rowsWritten());
}

void StreamingExport::onFinished(quint64 executionId, const db::CommandSummary& summary) {
    if (executionId != m_executionId) {
        return;
    }
    if (summary.error.isError()) {
        // Rows may already have been written. They are not kept: half a table
        // in a file called after the whole one is worse than no file.
        fail(summary.error.toDisplayString());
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

    if (!QFile::setPermissions(m_path, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        emit failed(QObject::tr("The file was written, but its permissions could not be "
                                "restricted to you alone. Check who else can read %1.")
                        .arg(m_path));
    }
    emit finished(rows, m_path);
    deleteLater();
}

ExportOutcome
exportResult(const ResultTableModel& model, const QString& path, const db::ExportOptions& options) {
    ExportOutcome outcome;

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        outcome.error = file.errorString();
        return outcome;
    }

    db::ResultExporter exporter(file, model.columns(), options);
    const auto fail = [&](QSaveFile& target) {
        outcome.error = exporter.error().isEmpty() ? target.errorString() : exporter.error();
        target.cancelWriting();
        return outcome;
    };

    if (!exporter.begin()) {
        return fail(file);
    }
    for (const db::ResultChunk* chunk : model.chunks()) {
        if (!exporter.writeChunk(*chunk)) {
            return fail(file);
        }
    }
    if (!exporter.end()) {
        return fail(file);
    }

    if (!file.commit()) {
        outcome.error = file.errorString();
        return outcome;
    }

    // Only ever narrower than the umask already made it. Reported rather than
    // ignored: an export the user believes is private but is not is exactly
    // the failure this is here to prevent.
    if (!QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        outcome.warning =
            QObject::tr("The file was written, but its permissions could not be restricted "
                        "to you alone. Check who else can read %1.")
                .arg(path);
    }

    outcome.ok = true;
    outcome.rows = exporter.rowsWritten();
    return outcome;
}

} // namespace bazashi::ui
