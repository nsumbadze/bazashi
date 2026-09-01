// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ExportRunner.h"

#include <QFile>
#include <QFileDevice>
#include <QSaveFile>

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
