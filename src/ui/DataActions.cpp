// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/DataActions.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMessageBox>
#include <QStatusBar>
#include <QTabWidget>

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
#include "ui/StructureDialog.h"
#include "ui/TableTab.h"

namespace bazashi::ui {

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

    ExportDialog dialog(subject, &m_parent);
    if (runDialog(dialog) != QDialog::Accepted) {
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
    const quint64 execution = connection->executeBound(
        statement.sql, statement.parameters, db::ResultLimits::streaming());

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

void DataActions::dump(app::Connection& connection) {
    DumpDialog dialog(
        connection.config(), passwordFor(connection), DumpDialog::Mode::Dump, &m_parent);
    static_cast<void>(runDialog(dialog));
}

void DataActions::restore(app::Connection& connection) {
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

    DumpDialog dialog(
        connection.config(), passwordFor(connection), DumpDialog::Mode::Restore, &m_parent);
    static_cast<void>(runDialog(dialog));
}

} // namespace bazashi::ui
