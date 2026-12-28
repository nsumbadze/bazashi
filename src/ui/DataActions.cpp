// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/DataActions.h"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QStatusBar>
#include <QTabWidget>

#include <algorithm>
#include <memory>

#include "app/Connection.h"
#include "app/SchemaCatalog.h"
#include "app/SecretStore.h"
#include "ui/DialogRunner.h"
#include "ui/DumpDialog.h"
#include "ui/ExportDialog.h"
#include "ui/ExportRunner.h"
#include "ui/ImportDialog.h"
#include "ui/QueryTab.h"
#include "ui/ResultTableModel.h"
#include "ui/SafetyPrompt.h"
#include "ui/ScriptTab.h"
#include "ui/StructureDialog.h"
#include "ui/TableTab.h"

namespace bazashi::ui {
namespace {

/// "migrate-line-12": the file the result came from and where in it. Digits
/// without grouping, because a separator in a file name is a surprise.
QString scriptResultName(const QString& scriptPath, qint64 line) {
    return QStringLiteral("%1-line-%2")
        .arg(QFileInfo(scriptPath).completeBaseName(), QString::number(line));
}

/// One name per result, in the same order, without an extension. Two results
/// can start on one line -- `SELECT 1; SELECT 2;` -- and then both carry their
/// statement number too, so neither file overwrites the other.
QStringList scriptResultNames(const QString& scriptPath,
                              const QList<ScriptTab::KeptResult>& results) {
    QStringList names;
    names.reserve(results.size());
    for (const ScriptTab::KeptResult& result : results) {
        const bool shared =
            std::ranges::count_if(results, [&result](const ScriptTab::KeptResult& other) {
                return other.line == result.line;
            }) > 1;
        QString name = scriptResultName(scriptPath, result.line);
        if (shared) {
            name += QStringLiteral("-statement-%1").arg(QString::number(result.ordinal));
        }
        names.append(name);
    }
    return names;
}

/// The file each result is written to, in the same order.
QStringList scriptResultFileNames(const QString& scriptPath,
                                  const QList<ScriptTab::KeptResult>& results,
                                  db::ExportFormat format) {
    const QString extension = QString::fromLatin1(db::fileExtension(format));
    QStringList names = scriptResultNames(scriptPath, results);
    for (QString& name : names) {
        name += QLatin1Char('.') + extension;
    }
    return names;
}

/// `text` as a JSON string literal, quotes included.
QString jsonString(const QString& text) {
    const QByteArray array =
        QJsonDocument(QJsonArray{QJsonValue(text)}).toJson(QJsonDocument::Compact);
    // `["..."]`: the brackets are the array's, the rest is the string.
    return QString::fromUtf8(array.mid(1, array.size() - 2));
}

/// The results "Export all results" writes, from the tab in front: a SQL
/// file run's, or a console's run of several statements. Empty for anything
/// else.
QList<ScriptTab::KeptResult> resultsOf(QWidget* tab) {
    if (const auto* script = qobject_cast<ScriptTab*>(tab)) {
        return script->results();
    }
    QList<ScriptTab::KeptResult> results;
    if (const auto* query = qobject_cast<QueryTab*>(tab)) {
        for (const QueryTab::BatchResult& result : query->batchResults()) {
            results.append(ScriptTab::KeptResult{
                .model = result.model, .line = result.line, .ordinal = result.ordinal});
        }
    }
    return results;
}

/// What the files are named after: the SQL file, or "console" for a console
/// that is not one.
QString sourcePathOf(QWidget* tab) {
    if (const auto* script = qobject_cast<ScriptTab*>(tab)) {
        return script->path();
    }
    if (const auto* query = qobject_cast<QueryTab*>(tab); query != nullptr) {
        if (!query->filePath().isEmpty()) {
            return query->filePath();
        }
    }
    return QStringLiteral("console");
}

/// "1 row", "1,234 rows".
QString rowCountText(quint64 rows) {
    return rows == 1
               ? DataActions::tr("1 row")
               : DataActions::tr("%1 rows").arg(QLocale().toString(static_cast<qulonglong>(rows)));
}

} // namespace

DataActions::DataActions(QTabWidget& tabs, QStatusBar& statusBar, QWidget& parent)
    : QObject(&parent),
      m_tabs(tabs),
      m_statusBar(statusBar),
      m_parent(parent) {}

QString DataActions::passwordFor(const app::Connection& connection) {
    return app::SessionPasswords::shared().recall(connection.config().id);
}

ResultTableModel* DataActions::currentResultModel() const {
    QWidget* widget = m_tabs.currentWidget();
    if (auto* query = qobject_cast<QueryTab*>(widget)) {
        return query->resultModel();
    }
    if (auto* table = qobject_cast<TableTab*>(widget)) {
        return table->resultModel();
    }
    if (auto* script = qobject_cast<ScriptTab*>(widget)) {
        const std::optional<ScriptTab::KeptResult> result = script->currentResult();
        return result ? result->model : nullptr;
    }
    return nullptr;
}

db::TableQuery DataActions::relationInFront(const db::TableQuery& fallback) const {
    // The browse tab in front knows exactly which relation it is showing. The
    // fallback is the sidebar selection, which the window supplies because the
    // sidebar is not this class's business.
    if (auto* table = qobject_cast<TableTab*>(m_tabs.currentWidget())) {
        db::TableQuery target;
        target.schema = table->query().schema;
        target.relation = table->query().relation;
        return target;
    }
    return fallback;
}

void DataActions::exportResult() {
    ResultTableModel* model = currentResultModel();
    if (model == nullptr || model->columnCount() == 0) {
        return;
    }

    ExportSubject subject;
    subject.rowsLoaded = model->rowCount();
    subject.complete = model->isFinished();
    subject.pendingEdits = model->pendingCount();
    subject.baseName = QStringLiteral("query-result");
    for (const db::ColumnMeta& column : model->columns()) {
        subject.columnNames.append(column.name);
    }

    // A browse tab knows which relation the rows came from, so it can offer
    // SQL INSERTs that name it and can read the whole thing again. A console
    // cannot: its rows may come from a join, and guessing a table there would
    // produce a file that inserts into the wrong place.
    auto* table = qobject_cast<TableTab*>(m_tabs.currentWidget());
    if (table != nullptr) {
        subject.qualifiedTable =
            app::Connection::quotedTableName(table->query().schema, table->query().relation);
        subject.baseName = table->query().relation;
        subject.totalRows = table->totalRows();
    }

    // A SQL file's result has no table behind it either, so it is offered the
    // way a console result is. What it adds is where it came from, and that
    // the run may have kept only the first rows of it.
    if (auto* script = qobject_cast<ScriptTab*>(m_tabs.currentWidget())) {
        if (const std::optional<ScriptTab::KeptResult> result = script->currentResult()) {
            subject.baseName = scriptResultName(script->path(), result->line);
            subject.cutToFirstRows = result->truncated;
        }
    }

    // The dialog spins an event loop of its own, and a script run still going
    // can push this result out while it is open.
    const QPointer<ResultTableModel> guard(model);
    ExportDialog dialog(subject, &m_parent);
    if (runDialog(dialog) != QDialog::Accepted) {
        return;
    }
    const bool copy = dialog.action() == ExportDialog::Action::Copy;
    if (guard.isNull()) {
        QMessageBox::warning(&m_parent,
                             copy ? tr("Copy failed") : tr("Export failed"),
                             copy ? tr("The result is no longer there: a newer one replaced it "
                                       "while the dialog was open. Nothing was copied.")
                                  : tr("The result is no longer there: a newer one replaced it "
                                       "while the dialog was open. Nothing was written."));
        return;
    }

    // The loaded rows only, whatever the rows box says: the dialog does not
    // offer Copy for the whole table, which is a file's job.
    if (copy) {
        const TextExport copied = exportResultToText(*model, dialog.options());
        if (!copied.ok) {
            QMessageBox::warning(
                &m_parent, tr("Copy failed"), tr("Nothing was copied.\n\n%1").arg(copied.error));
            return;
        }
        QGuiApplication::clipboard()->setText(copied.text);
        m_statusBar.showMessage(tr("Copied %1 to the clipboard").arg(rowCountText(copied.rows)),
                                6000);
        return;
    }

    const QString path = dialog.filePath();
    if (dialog.exportsWholeTable() && table != nullptr && table->connection() != nullptr) {
        exportWholeTable(*table, path, dialog.options());
        return;
    }

    const ExportOutcome outcome = ui::exportResult(*model, path, dialog.options());
    if (!outcome.ok) {
        QMessageBox::warning(&m_parent,
                             tr("Export failed"),
                             tr("%1 was not written.\n\n%2").arg(path, outcome.error));
        return;
    }
    m_statusBar.showMessage(
        tr("Wrote %n row(s) to %1", nullptr, static_cast<int>(outcome.rows)).arg(path), 6000);
}

void DataActions::exportAllResults() {
    QWidget* front = m_tabs.currentWidget();
    const QList<ScriptTab::KeptResult> offered = resultsOf(front);
    if (offered.isEmpty()) {
        return;
    }

    ExportSubject subject;
    subject.baseName = QFileInfo(sourcePathOf(front)).completeBaseName();
    ExportBatch batch;
    batch.results = static_cast<int>(offered.size());
    batch.cut = static_cast<int>(std::ranges::count_if(
        offered, [](const ScriptTab::KeptResult& result) { return result.truncated; }));
    if (const auto* script = qobject_cast<ScriptTab*>(front)) {
        batch.notKept = script->resultsNotKept();
    }
    subject.batch = batch;

    const QPointer<QWidget> guard(front);
    ExportDialog dialog(subject, &m_parent);
    if (runDialog(dialog) != QDialog::Accepted) {
        return;
    }
    const QString folder = dialog.filePath();
    if (guard.isNull()) {
        return;
    }
    if (dialog.action() == ExportDialog::Action::Copy) {
        copyAllResults(*guard, dialog.options());
        return;
    }
    if (!QFileInfo(folder).isDir()) {
        QMessageBox::warning(&m_parent,
                             tr("Export failed"),
                             tr("%1 is not a folder. Nothing was written.").arg(folder));
        return;
    }

    // Read again rather than trusting what the dialog was shown: a run still
    // going can replace results while the dialog is open.
    const QList<ScriptTab::KeptResult> results = resultsOf(guard);
    // Guarded now, before the question below spins an event loop of its own.
    QList<QPointer<ResultTableModel>> models;
    for (const ScriptTab::KeptResult& result : results) {
        models.append(QPointer<ResultTableModel>(result.model));
    }
    const db::ExportOptions options = dialog.options();
    const QStringList names = scriptResultFileNames(sourcePathOf(guard), results, options.format);
    const QDir directory(folder);

    int existing = 0;
    for (const QString& name : names) {
        existing += QFileInfo::exists(directory.filePath(name)) ? 1 : 0;
    }
    // Asked once, for all of them: a question per file is twenty questions
    // nobody reads past the second.
    if (existing > 0) {
        const QString text =
            existing == 1
                ? tr("1 of the %1 files already exists in %2 and would be replaced.")
                      .arg(QLocale().toString(names.size()), folder)
                : tr("%1 of the %2 files already exist in %3 and would be replaced.")
                      .arg(QLocale().toString(existing), QLocale().toString(names.size()), folder);
        if (QMessageBox::question(&m_parent,
                                  tr("Replace files?"),
                                  text,
                                  QMessageBox::Yes | QMessageBox::No,
                                  QMessageBox::No) != QMessageBox::Yes) {
            return;
        }
    }

    // Every model must still be there, or the files would not be the results
    // that were counted.
    if (guard.isNull() || models.isEmpty() ||
        std::ranges::any_of(
            models, [](const QPointer<ResultTableModel>& model) { return model.isNull(); })) {
        QMessageBox::warning(&m_parent,
                             tr("Export failed"),
                             tr("The results changed while you were choosing. Nothing was "
                                "written."));
        return;
    }

    // One file at a time, each through the ordinary export: QSaveFile and
    // owner-only, every one. A failure stops there and keeps what was already
    // written -- those files are complete, and deleting them would take away
    // work that succeeded.
    quint64 rows = 0;
    int written = 0;
    for (qsizetype index = 0; index < results.size(); ++index) {
        const ScriptTab::KeptResult& result = results.at(index);
        const QString path = directory.filePath(names.at(index));
        const ExportOutcome outcome = ui::exportResult(*models.at(index), path, options);
        if (!outcome.ok) {
            QString done = tr("No file was written.");
            if (written == 1) {
                done = tr("1 file was written before it, to %1.").arg(folder);
            } else if (written > 1) {
                done = tr("%1 files were written before it, to %2.")
                           .arg(QLocale().toString(written), folder);
            }
            QMessageBox::warning(
                &m_parent,
                tr("Export stopped"),
                tr("The result from line %1 (statement %2) was not written to %3.\n\n%4\n\n%5")
                    .arg(QLocale().toString(result.line),
                         QLocale().toString(result.ordinal),
                         path,
                         outcome.error,
                         done));
            return;
        }
        rows += outcome.rows;
        ++written;
    }

    const QString rowsText = rowCountText(rows);
    m_statusBar.showMessage(
        written == 1
            ? tr("Wrote 1 result (%1) to %2").arg(rowsText, folder)
            : tr("Wrote %1 results (%2) to %3").arg(QLocale().toString(written), rowsText, folder),
        8000);
}

void DataActions::copyAllResults(QWidget& front, const db::ExportOptions& options) {
    // Read again rather than trusting what the dialog was shown: a run still
    // going can replace results while the dialog is open. Nothing below spins
    // an event loop, so these stay the results until the clipboard has them.
    const QList<ScriptTab::KeptResult> results = resultsOf(&front);
    if (results.isEmpty() || std::ranges::any_of(results, [](const ScriptTab::KeptResult& result) {
            return result.model == nullptr;
        })) {
        QMessageBox::warning(&m_parent,
                             tr("Copy failed"),
                             tr("The results changed while you were choosing. Nothing was "
                                "copied."));
        return;
    }
    const QStringList names = scriptResultNames(sourcePathOf(&front), results);
    const bool json = options.format == db::ExportFormat::Json;

    // One after another, each under the name its file would have. JSON gets
    // one object keyed by those names instead, so that what is copied is
    // still JSON; a comment line would make it something nothing parses.
    QStringList blocks;
    blocks.reserve(results.size());
    quint64 rows = 0;
    for (qsizetype index = 0; index < results.size(); ++index) {
        const ScriptTab::KeptResult& result = results.at(index);
        const TextExport copied = exportResultToText(*result.model, options);
        if (!copied.ok) {
            // All or nothing: half the results on the clipboard looks like all
            // of them once it is pasted.
            QMessageBox::warning(&m_parent,
                                 tr("Copy failed"),
                                 tr("The result from line %1 (statement %2) could not be "
                                    "copied.\n\n%3\n\nNothing was copied.")
                                     .arg(QLocale().toString(result.line),
                                          QLocale().toString(result.ordinal),
                                          copied.error));
            return;
        }
        rows += copied.rows;
        QString text = copied.text;
        if (json) {
            while (text.endsWith(QLatin1Char('\n'))) {
                text.chop(1);
            }
            blocks.append(jsonString(names.at(index)) + QStringLiteral(": ") + text);
            continue;
        }
        if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n'))) {
            text += QLatin1Char('\n');
        }
        blocks.append(QStringLiteral("-- ") + names.at(index) + QLatin1Char('\n') + text);
    }

    QGuiApplication::clipboard()->setText(
        json ? QStringLiteral("{\n") + blocks.join(QStringLiteral(",\n")) + QStringLiteral("\n}\n")
             : blocks.join(QLatin1Char('\n')));
    const QString rowsText = rowCountText(rows);
    m_statusBar.showMessage(results.size() == 1
                                ? tr("Copied 1 result (%1) to the clipboard").arg(rowsText)
                                : tr("Copied %1 results (%2) to the clipboard")
                                      .arg(QLocale().toString(results.size()), rowsText),
                            8000);
}

void DataActions::exportWholeTable(TableTab& tab,
                                   const QString& path,
                                   const db::ExportOptions& options) {
    app::Connection* connection = tab.connection();

    // The tab's own filters and sort, without its paging: what the user is
    // looking at, all of it. A paged statement with a huge limit would cut the
    // file short on a table that grew between the count and the read.
    db::TableQuery query = tab.query();
    query.offset = 0;
    query.limit = 0;

    const db::BoundStatement statement = app::Connection::selectAllStatement(query);
    const quint64 execution =
        connection->executeBound(statement.sql, statement.parameters, wholeTableLimits(options));

    auto* streaming = new StreamingExport(*connection, execution, path, options, this);
    connect(streaming, &StreamingExport::progress, this, [this, path](quint64 rows) {
        m_statusBar.showMessage(tr("Exporting to %1 — %L2 rows…").arg(path).arg(rows));
    });
    connect(streaming, &StreamingExport::finished, this, [this](quint64 rows, const QString& file) {
        m_statusBar.showMessage(tr("Wrote %L1 rows to %2.").arg(rows).arg(file), 8000);
    });
    connect(streaming, &StreamingExport::failed, this, [this, path](const QString& message) {
        m_statusBar.clearMessage();
        QMessageBox::warning(
            &m_parent, tr("Export failed"), tr("%1 was not written.\n\n%2").arg(path, message));
    });

    m_statusBar.showMessage(tr("Exporting to %1…").arg(path));
}

void DataActions::importInto(app::Connection& connection, const db::TableQuery& target) {
    if (!connection.isOpen() || target.relation.isEmpty()) {
        return;
    }

    ImportDialog dialog(connection, target.schema, target.relation, &m_parent);
    if (runDialog(dialog) != QDialog::Accepted) {
        return;
    }

    // Built for the prompt only: Connection writes the real one, with the
    // columns that were mapped.
    const QString copy = QStringLiteral("COPY %1 FROM STDIN")
                             .arg(app::Connection::quotedTableName(target.schema, target.relation));
    if (!confirmStatements(&m_parent, connection.config(), {copy})) {
        return;
    }

    std::shared_ptr<db::ImportSource> source = dialog.buildSource();
    if (source == nullptr) {
        QMessageBox::warning(
            &m_parent, tr("Import failed"), tr("%1 could not be opened.").arg(dialog.filePath()));
        return;
    }

    const db::ImportTarget importTarget = dialog.target();
    const QString label = QStringLiteral("%1.%2").arg(importTarget.schema, importTarget.relation);
    app::Connection* pointer = &connection;

    // Reported through the status bar rather than a modal progress box: the
    // import runs on the connection's own thread, and blocking the interface
    // to watch it would stop the user cancelling anything else.
    auto* progress = new QMetaObject::Connection;
    *progress =
        connect(pointer, &app::Connection::importProgress, this, [this, label](qint64 rows) {
            m_statusBar.showMessage(tr("Importing into %1 — %L2 rows…").arg(label).arg(rows));
        });

    const auto finish = [this, pointer, progress] {
        disconnect(*progress);
        delete progress;
        emit relationsChanged(pointer);
    };

    connect(
        pointer,
        &app::Connection::importFinished,
        this,
        [this, label, finish](qint64 rows) {
            finish();
            m_statusBar.showMessage(tr("Imported %L1 rows into %2.").arg(rows).arg(label), 8000);
        },
        Qt::SingleShotConnection);

    connect(
        pointer,
        &app::Connection::importFailed,
        this,
        [this, finish](const core::Error& error) {
            finish();
            m_statusBar.clearMessage();
            QMessageBox::warning(&m_parent,
                                 tr("Nothing was imported"),
                                 error.nextAction().isEmpty()
                                     ? error.message()
                                     : tr("%1\n\n%2").arg(error.message(), error.nextAction()));
        },
        Qt::SingleShotConnection);

    if (!connection.importRows(importTarget, std::move(source))) {
        finish();
    }
}

void DataActions::showStructure(app::Connection& connection, const db::TableQuery& target) {
    if (!connection.isOpen() || target.relation.isEmpty()) {
        return;
    }
    StructureDialog dialog(connection, target.schema, target.relation, &m_parent);
    static_cast<void>(runDialog(dialog));
}

void DataActions::copyDdl(app::Connection& connection, const db::TableQuery& target) {
    if (!connection.isOpen() || target.relation.isEmpty()) {
        return;
    }

    // The connection reports every catalog result on the same two signals, so
    // both listeners filter by this request's id and let go once it lands.
    struct Pending {
        quint64 executionId = 0;
        QList<db::ResultChunkPtr> chunks;
        QMetaObject::Connection rows;
        QMetaObject::Connection finished;
    };
    auto pending = std::make_shared<Pending>();
    const QString schema = target.schema;
    const QString relation = target.relation;

    pending->rows = connect(&connection,
                            &app::Connection::rowsChunk,
                            this,
                            [pending](quint64 executionId, const db::ResultChunkPtr& chunk) {
                                if (executionId == pending->executionId) {
                                    pending->chunks.append(chunk);
                                }
                            });
    pending->finished = connect(
        &connection,
        &app::Connection::resultFinished,
        this,
        [this, pending, schema, relation](quint64 executionId, const db::CommandSummary& summary) {
            if (executionId != pending->executionId) {
                return;
            }
            disconnect(pending->rows);
            disconnect(pending->finished);

            const core::sql::DdlScript script =
                summary.error.isError()
                    ? core::sql::DdlScript{.text = {}, .problem = summary.error.message()}
                    : app::parseTableDdl(pending->chunks);
            if (!script.isUsable()) {
                m_statusBar.showMessage(
                    tr("No DDL for %1.%2: %3").arg(schema, relation, script.problem), 12000);
                return;
            }
            QGuiApplication::clipboard()->setText(script.text);
            m_statusBar.showMessage(StructureDialog::copiedMessage(schema, relation), 6000);
        });

    pending->executionId = connection.requestTableDefinition(schema, relation);
    m_statusBar.showMessage(tr("Reading the definition of %1.%2\u2026").arg(schema, relation));
}

std::optional<db::ConnectionConfig> DataActions::toolTarget(const app::Connection& connection) {
    if (std::optional<db::ConnectionConfig> target = connection.sessionTarget()) {
        return target;
    }
    if (connection.config().sshEnabled) {
        return std::nullopt;
    }
    return connection.config();
}

void DataActions::dump(app::Connection& connection) {
    const std::optional<db::ConnectionConfig> target = toolTarget(connection);
    if (!target) {
        m_statusBar.showMessage(
            tr("Open the connection first: a dump goes through its SSH tunnel."), 8000);
        return;
    }
    DumpDialog dialog(*target, passwordFor(connection), DumpDialog::Mode::Dump, &m_parent);
    static_cast<void>(runDialog(dialog));
}

void DataActions::restore(app::Connection& connection) {
    if (!toolTarget(connection)) {
        m_statusBar.showMessage(
            tr("Open the connection first: a restore goes through its SSH tunnel."), 8000);
        return;
    }
    // Restoring writes over every table in the database, so it asks once and
    // names it: the database is the thing people get wrong when two
    // connections differ only by that.
    if (QMessageBox::question(
            &m_parent,
            tr("Restore into %1?").arg(connection.config().database),
            tr("A restore writes over the objects in %1 on %2.\n\nThere is no undo.")
                .arg(connection.config().database, connection.config().displayTarget()),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No) != QMessageBox::Yes) {
        return;
    }

    // Asked again after the question: the connection can close while it is up.
    const std::optional<db::ConnectionConfig> target = toolTarget(connection);
    if (!target) {
        return;
    }
    DumpDialog dialog(*target, passwordFor(connection), DumpDialog::Mode::Restore, &m_parent);
    static_cast<void>(runDialog(dialog));
}

} // namespace bazashi::ui
