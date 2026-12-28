// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Connection.h"

#include <QElapsedTimer>
#include <QThread>

#include <utility>

#include "app/DbIoPool.h"
#include "app/SshTunnel.h"
#include "db/pg/PgIdentifier.h"
#include "db/pg/PgIntrospect.h"
#include "db/pg/PgRowEdit.h"
#include "db/pg/PgRowImport.h"
#include "db/pg/PgSession.h"
#include "db/pg/PgTableQuery.h"

namespace bazashi::app {
namespace {

/// A monotonic clock the queue-wait measurements share.
qint64 nowNs() {
    static QElapsedTimer timer = [] {
        QElapsedTimer started;
        started.start();
        return started;
    }();
    return timer.nsecsElapsed();
}

} // namespace

Connection::Connection(db::ConnectionConfig config, QObject* parent)
    : QObject(parent),
      m_config(std::move(config)) {
    // The metadata session gets its own thread when the pool has more than one,
    // so a large result being converted on the query thread cannot delay the
    // sidebar either.
    m_query = createSession(DbIoPool::shared().nextThread(), true);
    m_metadata = createSession(DbIoPool::shared().nextThread(), false);
}

Connection::~Connection() {
    // deleteLater on the owning thread: a session must be destroyed where it
    // lives, because its socket notifiers belong to that thread's dispatcher.
    for (db::pg::PgSession* session : {m_query, m_metadata}) {
        if (session == nullptr) {
            continue;
        }
        QMetaObject::invokeMethod(
            session, [session] { session->close(); }, Qt::BlockingQueuedConnection);
        session->deleteLater();
    }
}

db::pg::PgSession* Connection::createSession(QThread* thread, bool isQuerySession) {
    auto* session = new db::pg::PgSession(nullptr, DbIoPool::shared().resultMemoryBudget());
    if (!isQuerySession) {
        session->restrictToCatalog();
    }
    if (thread != nullptr) {
        session->moveToThread(thread);
    }
    wireSession(session, isQuerySession);
    return session;
}

void Connection::wireSession(db::pg::PgSession* session, bool isQuerySession) {
    connect(session,
            &db::pg::PgSession::opened,
            this,
            [this, isQuerySession](const db::Capabilities& capabilities) {
                m_capabilities = capabilities;
                if (isQuerySession) {
                    // A session that has just finished connecting is idle, and
                    // saying so beats reporting Unknown until the first
                    // statement happens to run. The indicator and the Commit
                    // command both read this.
                    setTransactionState(db::TransactionState::Idle);
                }
                if (++m_openedSessions == 2 && !m_openFailed) {
                    m_open = true;
                    emit opened();
                    pumpQueue();
                    pumpMetadataQueue();
                }
            });

    connect(session, &db::pg::PgSession::lost, this, [this](const core::Error& error) {
        if (!m_open) {
            return;
        }
        // Marked closed the moment the link goes, so the sidebar says offline
        // and every command that needs a connection greys out. Left alone, the
        // connection kept claiming to be open until the next statement failed.
        //
        // Deliberately *not* reconnected here. A new session is a new session:
        // an open transaction is gone, and silently opening another would let
        // the next statement run outside the transaction the user believes
        // they are in. Reconnect is one keystroke and it is theirs to press.
        m_open = false;
        m_openedSessions = 0;
        m_editStage = EditStage::Idle;
        m_columnFacts.clear();
        m_columnFactLookups.clear();
        // An import in flight ends here, and says so: whoever is waiting for
        // importFinished or importFailed would otherwise wait forever.
        const bool importing = m_importStage != ImportStage::Idle;
        m_importStage = ImportStage::Idle;
        m_importSource.reset();
        setTransactionState(db::TransactionState::Idle);
        if (importing) {
            emit importFailed(core::Error(error).withNextAction(
                QObject::tr("Nothing was imported: the server rolls back when the connection "
                            "drops.")));
        }
        emit connectionLost(error);
        emit closed();
    });

    connect(session, &db::pg::PgSession::openFailed, this, [this](const core::Error& error) {
        // One failure is enough; reporting the second would show the user two
        // dialogs for one problem.
        if (m_openFailed) {
            return;
        }
        m_openFailed = true;
        m_open = false;
        emit openFailed(error);
    });

    connect(session,
            &db::pg::PgSession::resultStarted,
            this,
            [this](quint64 id, const QList<db::ColumnMeta>& columns) {
                emit resultStarted(id, columns);
            });

    connect(session,
            &db::pg::PgSession::rowsChunk,
            this,
            [this](quint64 id, const db::ResultChunkPtr& chunk) {
                if (const auto lookup = m_columnFactLookups.find(id);
                    lookup != m_columnFactLookups.end()) {
                    lookup->chunks.append(chunk);
                }
                emit rowsChunk(id, chunk);
            });

    const auto finished = [this, isQuerySession](quint64 id, const db::CommandSummary& summary) {
        if (isQuerySession) {
            setTransactionState(summary.transactionState);
        }
        finishExecution(id, summary);
        finishColumnFactLookup(id, summary);
    };
    connect(session, &db::pg::PgSession::resultFinished, this, finished);
    // A COPY ends like any statement: it frees the session, reports its
    // transaction state and moves the import on.
    connect(session, &db::pg::PgSession::copyFinished, this, finished);
    connect(session, &db::pg::PgSession::copyWantsData, this, &Connection::feedImportCopy);
}

void Connection::setTransactionState(db::TransactionState state) {
    // Unknown arrives between a failed statement and a reconnect; treating it
    // as "no transaction" would clear an indicator while a transaction is
    // still open on the server, so the last known answer stands until the
    // session says otherwise.
    if (state == db::TransactionState::Unknown || state == m_transactionState) {
        return;
    }
    m_transactionState = state;
    emit transactionStateChanged(m_transactionState);
}

quint64 Connection::commit() {
    return endTransaction(QStringLiteral("COMMIT"));
}

quint64 Connection::rollback() {
    return endTransaction(QStringLiteral("ROLLBACK"));
}

quint64 Connection::endTransaction(const QString& statement) {
    if (!db::isInTransaction(m_transactionState)) {
        return 0;
    }
    // Sent through execute() rather than around it: it queues behind a running
    // statement, reports its duration and its error like anything else, and
    // shows up in the same place the user watches everything else happen.
    core::QuerySourceSpan span;
    span.submittedText = statement;
    span.editorLengthUtf16 = static_cast<int>(statement.size());
    return execute(statement, span);
}

void Connection::open(const QString& password) {
    m_openedSessions = 0;
    m_openFailed = false;
    m_open = false;

    db::ConnectionConfig target = m_config;
    if (m_config.sshEnabled) {
        // Raised before the sessions, and synchronously: there is nothing to
        // connect to until the forward is up, and reporting "could not reach
        // the database" when the real answer is "the jump host refused your
        // key" would send the user looking in the wrong place.
        m_tunnel = std::make_unique<SshTunnel>();
        if (!m_tunnel->open(m_config)) {
            const QString reason = m_tunnel->error();
            m_tunnel.reset();
            m_openFailed = true;
            emit openFailed(
                core::Error(core::ErrorKind::Connection,
                            QObject::tr("The SSH tunnel could not be opened: %1").arg(reason))
                    .withNextAction(
                        QObject::tr(
                            "Check that you can run `ssh %1` yourself, and that the host is in "
                            "your known_hosts.")
                            .arg(m_config.sshHost)));
            return;
        }
        target = SshTunnel::throughTunnel(m_config, m_tunnel->localPort());
    }

    for (db::pg::PgSession* session : {m_query, m_metadata}) {
        // `target` is captured by value, so each session gets its own copy that
        // outlives this function -- the lambda runs later, on the session's own
        // thread.
        QMetaObject::invokeMethod(
            session,
            [session, target, password] { session->open(target, password); },
            Qt::QueuedConnection);
    }
}

std::optional<db::ConnectionConfig> Connection::sessionTarget() const {
    if (!m_open) {
        return std::nullopt;
    }
    if (m_tunnel) {
        return SshTunnel::throughTunnel(m_config, m_tunnel->localPort());
    }
    return m_config;
}

void Connection::close() {
    m_queue.clear();
    m_metadataQueue.clear();
    // What the catalog said belongs to that session's database: reopened, the
    // connection may be looking at another one, or at tables recreated since.
    m_columnFacts.clear();
    m_columnFactLookups.clear();
    m_running = 0;
    m_metadataRunning = 0;
    m_open = false;
    m_openedSessions = 0;

    // A half-finished write dies with the connection. Left set, these stages
    // would refuse every later edit and import on this connection for the rest
    // of the run, waiting for a result from a session that has gone.
    m_editStage = EditStage::Idle;
    m_importStage = ImportStage::Idle;
    m_importSource.reset();

    // Dropping the connection rolls an open transaction back on the server, so
    // the indicator has to go with it rather than outlive what it describes.
    setTransactionState(db::TransactionState::Idle);

    for (db::pg::PgSession* session : {m_query, m_metadata}) {
        QMetaObject::invokeMethod(session, [session] { session->close(); }, Qt::QueuedConnection);
    }
    // After the sessions, so nothing is still writing into a forward that has
    // just been torn down.
    m_tunnel.reset();
    emit closed();
}

void Connection::applyConfig(db::ConnectionConfig config) {
    // The id is the Secret Service key and the workspace primary key; an edit
    // that changed it would orphan both.
    config.id = m_config.id;
    m_config = std::move(config);
    emit configChanged();
}

quint64 Connection::execute(const QString& sql, const core::QuerySourceSpan& span) {
    db::ExecuteRequest request;
    request.executionId = m_nextExecutionId++;
    request.sql = sql.toUtf8();
    request.span = span;

    m_queue.push_back(Pending{.request = std::move(request), .queuedAtNs = nowNs()});
    const quint64 executionId = m_queue.back().request.executionId;

    if (m_running != 0 || !m_open) {
        emit executionQueued(executionId, static_cast<int>(m_queue.size()));
    }
    pumpQueue();
    return executionId;
}

quint64 Connection::executeBound(const QString& sql,
                                 QList<std::optional<QByteArray>> parameters,
                                 db::ResultLimits resultLimits) {
    core::QuerySourceSpan span;
    span.submittedText = sql;
    span.editorLengthUtf16 = static_cast<int>(sql.size());

    db::ExecuteRequest request;
    request.executionId = m_nextExecutionId++;
    request.sql = sql.toUtf8();
    request.span = span;
    request.parameters = std::move(parameters);
    request.resultLimits = resultLimits;

    m_queue.push_back(Pending{.request = std::move(request), .queuedAtNs = nowNs()});
    const quint64 executionId = m_queue.back().request.executionId;
    if (m_running != 0 || !m_open) {
        emit executionQueued(executionId, static_cast<int>(m_queue.size()));
    }
    pumpQueue();
    return executionId;
}

quint64 Connection::executeMetadata(const QString& sql) {
    db::ExecuteRequest request;
    request.executionId = m_nextExecutionId++;
    request.sql = sql.toUtf8();
    request.span.submittedText = sql;
    request.span.editorLengthUtf16 = static_cast<int>(sql.size());

    // Queued rather than posted straight at the session. Expanding three
    // schemas in quick succession is one click each, and firing them all at a
    // session that can run one statement at a time turned the second and third
    // into "the connection is busy" errors in the sidebar. The user's action
    // was reasonable; the queue is ours to keep.
    const quint64 executionId = request.executionId;
    m_metadataQueue.push_back(Pending{.request = std::move(request), .queuedAtNs = nowNs()});
    pumpMetadataQueue();
    return executionId;
}

quint64 Connection::executeMetadata(const db::BoundStatement& statement) {
    return executeMetadataBound(statement.sql, statement.parameters);
}

quint64 Connection::executeMetadataBound(const QString& sql,
                                         QList<std::optional<QByteArray>> parameters) {
    db::ExecuteRequest request;
    request.executionId = m_nextExecutionId++;
    request.sql = sql.toUtf8();
    request.span.submittedText = sql;
    request.span.editorLengthUtf16 = static_cast<int>(sql.size());
    request.parameters = std::move(parameters);

    const quint64 executionId = request.executionId;
    m_metadataQueue.push_back(Pending{.request = std::move(request), .queuedAtNs = nowNs()});
    pumpMetadataQueue();
    return executionId;
}

void Connection::pumpMetadataQueue() {
    if (!m_open || m_metadataRunning != 0 || m_metadataQueue.empty()) {
        return;
    }

    Pending pending = std::move(m_metadataQueue.front());
    m_metadataQueue.pop_front();
    pending.request.queueWait = std::chrono::microseconds((nowNs() - pending.queuedAtNs) / 1000);
    m_metadataRunning = pending.request.executionId;

    db::pg::PgSession* session = m_metadata;
    const db::ExecuteRequest request = pending.request;
    QMetaObject::invokeMethod(
        session, [session, request] { session->execute(request); }, Qt::QueuedConnection);
}

QString Connection::quotedTableName(const QString& schema, const QString& relation) {
    if (schema.isEmpty()) {
        return db::pg::quoteIdentifier(relation);
    }
    return db::pg::qualifiedName(schema, relation);
}

db::EditPlan Connection::previewChanges(const db::ChangeSet& changes) {
    return db::pg::planEdits(changes);
}

bool Connection::applyChanges(const db::ChangeSet& changes) {
    if (m_editStage != EditStage::Idle) {
        return false;
    }
    if (changes.isEmpty()) {
        return false;
    }

    m_editPlan = db::pg::planEdits(changes);
    if (!m_editPlan.isUsable()) {
        emit editsFailed(core::Error(core::ErrorKind::Config,
                                     QObject::tr("These changes cannot be applied: %1.")
                                         .arg(QString::fromUtf8(db::toString(m_editPlan.refusal))))
                             .withNextAction(QObject::tr(
                                 "Edit through a query console, where you write the WHERE "
                                 "clause yourself.")));
        return false;
    }
    if (m_editPlan.statements.isEmpty()) {
        return false;
    }

    // An open transaction of the user's own would make this set part of it,
    // and our COMMIT would commit their work too.
    if (db::isInTransaction(m_transactionState)) {
        emit editsFailed(
            core::Error(core::ErrorKind::Config,
                        QObject::tr("This connection already has an open transaction."))
                .withNextAction(QObject::tr("Commit or roll it back first.")));
        return false;
    }

    m_editIndex = 0;
    m_editRowsAffected = 0;
    m_editError = {};
    m_editStage = EditStage::Beginning;
    m_editExecution = executeBound(QStringLiteral("BEGIN"), {});
    return true;
}

void Connection::sendNextEdit() {
    const db::BoundStatement& statement = m_editPlan.statements.at(m_editIndex);
    m_editExecution = executeBound(statement.sql, statement.parameters);
}

void Connection::failEdit(core::Error error) {
    m_editError = std::move(error);
    m_editStage = EditStage::RollingBack;
    m_editExecution = executeBound(QStringLiteral("ROLLBACK"), {});
}

void Connection::advanceEdit(quint64 executionId, const db::CommandSummary& summary) {
    if (executionId != m_editExecution) {
        return;
    }

    switch (m_editStage) {
    case EditStage::Beginning:
        if (summary.error.isError()) {
            m_editStage = EditStage::Idle;
            emit editsFailed(summary.error);
            return;
        }
        m_editStage = EditStage::Applying;
        sendNextEdit();
        return;

    case EditStage::Applying: {
        if (summary.error.isError()) {
            failEdit(summary.error);
            return;
        }

        // The check that makes an edit safe. Zero rows means the row moved
        // underneath the user between reading it and writing it; more than one
        // means the identity was not unique after all, and the other rows were
        // never looked at.
        if (summary.affectedRows != m_editPlan.expectedRowsPerStatement) {
            failEdit(core::Error(core::ErrorKind::Server,
                                 QObject::tr("A change matched %1 rows instead of one, so nothing "
                                             "was saved.")
                                     .arg(summary.affectedRows))
                         .withNextAction(QObject::tr("Refresh and try again -- the data changed "
                                                     "since it was read.")));
            return;
        }

        m_editRowsAffected += static_cast<int>(summary.affectedRows);
        ++m_editIndex;
        if (m_editIndex < m_editPlan.statements.size()) {
            sendNextEdit();
            return;
        }
        m_editStage = EditStage::Committing;
        m_editExecution = executeBound(QStringLiteral("COMMIT"), {});
        return;
    }

    case EditStage::Committing:
        m_editStage = EditStage::Idle;
        if (summary.error.isError()) {
            emit editsFailed(summary.error);
            return;
        }
        emit editsApplied(m_editRowsAffected);
        return;

    case EditStage::RollingBack:
        m_editStage = EditStage::Idle;
        // The rollback's own failure does not replace the reason we rolled
        // back, which is what the user needs to read.
        emit editsFailed(m_editError);
        return;

    case EditStage::Idle:
        return;
    }
}

// --- importing -------------------------------------------------------------

db::ImportPlan Connection::previewImport(const db::ImportTarget& target,
                                         const QList<db::ImportRow>& rows) {
    return db::pg::planImport(target, rows);
}

bool Connection::importRows(const db::ImportTarget& target,
                            std::shared_ptr<db::ImportSource> source,
                            int rowsPerBlock) {
    if (m_importStage != ImportStage::Idle || m_editStage != EditStage::Idle) {
        return false;
    }
    if (source == nullptr) {
        return false;
    }

    // The mapping is checked before a single row is read. A file of a million
    // rows that fails on the target after twenty minutes of parsing is a
    // failure that could have been reported immediately.
    const db::ImportPlan probe = db::pg::planCopy(target);
    if (!probe.isUsable()) {
        emit importFailed(core::Error(core::ErrorKind::Config,
                                      QObject::tr("This import cannot run: %1.")
                                          .arg(QString::fromUtf8(db::toString(probe.refusal)))));
        return false;
    }

    // An open transaction of the user's own would make this import part of it,
    // and our COMMIT would commit their work too.
    if (db::isInTransaction(m_transactionState)) {
        emit importFailed(
            core::Error(core::ErrorKind::Config,
                        QObject::tr("This connection already has an open transaction."))
                .withNextAction(QObject::tr("Commit or roll it back first.")));
        return false;
    }

    m_importTarget = target;
    m_importSource = std::move(source);
    m_importBatchRows = std::max(1, rowsPerBlock);
    m_importRows = 0;
    m_importError = {};
    m_importStage = ImportStage::Beginning;
    m_importExecution = executeBound(QStringLiteral("BEGIN"), {});
    return true;
}

void Connection::startImportCopy() {
    m_importStage = ImportStage::Copying;
    const db::ImportPlan plan = db::pg::planCopy(m_importTarget);
    m_importExecution = m_nextExecutionId++;
    // The COPY holds the query session from here to its end, as a statement
    // would: anything queued behind it waits.
    m_running = m_importExecution;
    db::pg::PgSession* session = m_query;
    const quint64 copyId = m_importExecution;
    const QByteArray sql = plan.statement.sql.toUtf8();
    QMetaObject::invokeMethod(
        session, [session, copyId, sql] { session->runCopy(copyId, sql); }, Qt::QueuedConnection);
}

void Connection::feedImportCopy(quint64 copyId) {
    if (m_importStage != ImportStage::Copying || copyId != m_importExecution ||
        m_importSource == nullptr) {
        return;
    }
    db::pg::PgSession* session = m_query;
    const auto end = [session, copyId](const QString& failure) {
        QMetaObject::invokeMethod(
            session,
            [session, copyId, failure] { session->endCopyInput(copyId, failure); },
            Qt::QueuedConnection);
    };

    QList<db::ImportRow> rows;
    if (!m_importSource->nextBatch(m_importBatchRows, rows)) {
        // Kept here, and reported instead of whatever the server says about
        // the aborted COPY: the file is what needs fixing.
        m_importError = core::Error(core::ErrorKind::Config, m_importSource->error())
                            .withNextAction(QObject::tr("Fix the file and import it again. Nothing "
                                                        "has been written."));
        end(m_importError.message());
        return;
    }
    if (rows.isEmpty()) {
        end({});
        return;
    }

    QByteArray block;
    const db::ImportRefusal refusal = db::pg::encodeCopyRows(m_importTarget, rows, block);
    if (refusal != db::ImportRefusal::None) {
        m_importError = core::Error(core::ErrorKind::Config,
                                    QObject::tr("Rows %1 to %2 cannot be imported: %3.")
                                        .arg(m_importRows + 1)
                                        .arg(m_importRows + rows.size())
                                        .arg(QString::fromUtf8(db::toString(refusal))))
                            .withNextAction(QObject::tr("Nothing has been written."));
        end(m_importError.message());
        return;
    }

    m_importRows += rows.size();
    emit importProgress(m_importRows);
    QMetaObject::invokeMethod(
        session,
        [session, copyId, block = std::move(block)]() mutable {
            session->appendCopyData(copyId, std::move(block));
        },
        Qt::QueuedConnection);
}

void Connection::failImport(core::Error error) {
    m_importError = std::move(error);
    m_importStage = ImportStage::RollingBack;
    m_importExecution = executeBound(QStringLiteral("ROLLBACK"), {});
}

void Connection::advanceImport(quint64 executionId, const db::CommandSummary& summary) {
    if (executionId != m_importExecution || m_importStage == ImportStage::Idle) {
        return;
    }

    const auto finish = [this](ImportStage stage) {
        m_importStage = stage;
        if (stage == ImportStage::Idle) {
            m_importSource.reset();
        }
    };

    switch (m_importStage) {
    case ImportStage::Beginning: {
        if (summary.error.isError()) {
            finish(ImportStage::Idle);
            emit importFailed(summary.error);
            return;
        }
        startImportCopy();
        return;
    }

    case ImportStage::Copying: {
        // An abort of our own -- the file failed -- is reported as itself; the
        // server's answer to it only says that the COPY was abandoned.
        if (m_importError.isError()) {
            failImport(m_importError);
            return;
        }
        if (summary.error.isError() && summary.error.kind() == core::ErrorKind::Connection) {
            // No ROLLBACK to send: the session is gone, and the server rolls
            // back a transaction whose connection drops.
            finish(ImportStage::Idle);
            emit importFailed(core::Error(summary.error)
                                  .withNextAction(QObject::tr("Nothing was imported: the server "
                                                              "rolls back when the connection "
                                                              "drops.")));
            return;
        }
        if (summary.error.isError()) {
            failImport(core::Error(summary.error)
                           .withNextAction(QObject::tr("Nothing was imported: the whole file is "
                                                       "rolled back.")));
            return;
        }

        // The check that makes the import trustworthy. Fewer rows than were
        // sent means a rule or a trigger dropped some, which is a different
        // table than the file describes.
        if (summary.affectedRows != m_importRows) {
            failImport(
                core::Error(core::ErrorKind::Server,
                            QObject::tr("%1 rows were sent and the server reported %2 imported, so "
                                        "nothing was imported.")
                                .arg(m_importRows)
                                .arg(summary.affectedRows))
                    .withNextAction(QObject::tr("A rule or trigger on the table may be "
                                                "redirecting rows.")));
            return;
        }

        // An empty file commits an empty transaction: nothing was wrong, and
        // nothing was written.
        m_importStage = ImportStage::Committing;
        m_importExecution = executeBound(QStringLiteral("COMMIT"), {});
        return;
    }

    case ImportStage::Committing:
        finish(ImportStage::Idle);
        if (summary.error.isError()) {
            emit importFailed(summary.error);
            return;
        }
        emit importFinished(m_importRows);
        return;

    case ImportStage::RollingBack:
        finish(ImportStage::Idle);
        // The rollback's own failure does not replace the reason we rolled
        // back, which is what the user needs to read.
        emit importFailed(m_importError);
        return;

    case ImportStage::Idle:
        return;
    }
}

quint64 Connection::requestForeignKeys(const QString& schema, const QString& relation) {
    return executeMetadata(db::pg::introspect::foreignKeysQuery(schema, relation));
}

bool Connection::requestColumnFacts(const QList<db::ColumnMeta>& columns) {
    if (!m_open) {
        return false;
    }
    const QList<TypeRef> types = m_columnFacts.unaskedTypes(columns);
    const QList<unsigned int> tables = m_columnFacts.unaskedTables(columns);
    if (types.isEmpty() && tables.isEmpty()) {
        // Everything has been asked about. Answered, or still on its way --
        // in which case the answer already outstanding will announce itself.
        return !m_columnFactLookups.isEmpty();
    }
    m_columnFacts.markAsked(types, tables);

    // Bound as arrays, never spliced into the text: the values are numbers,
    // and keeping it that way is the parameter's job, not ours.
    const auto oidArray = [](const auto& values, auto&& toText) {
        QStringList items;
        items.reserve(values.size());
        for (const auto& value : values) {
            items.append(toText(value));
        }
        return std::optional<QByteArray>(
            (QLatin1Char('{') + items.join(QLatin1Char(',')) + QLatin1Char('}')).toUtf8());
    };

    if (!types.isEmpty()) {
        const quint64 id = executeMetadataBound(
            db::pg::introspect::resultTypesQuery(),
            {oidArray(types, [](const TypeRef& type) { return QString::number(type.oid); }),
             oidArray(types, [](const TypeRef& type) { return QString::number(type.modifier); })});
        m_columnFactLookups.insert(id, ColumnFactLookup{.keys = false, .tables = {}, .chunks = {}});
        ++m_columnFactQueries;
    }
    if (!tables.isEmpty()) {
        const quint64 id = executeMetadataBound(
            db::pg::introspect::resultKeysQuery(),
            {oidArray(tables, [](unsigned int table) { return QString::number(table); })});
        m_columnFactLookups.insert(id,
                                   ColumnFactLookup{.keys = true, .tables = tables, .chunks = {}});
        ++m_columnFactQueries;
    }
    return true;
}

void Connection::finishColumnFactLookup(quint64 executionId, const db::CommandSummary& summary) {
    const auto it = m_columnFactLookups.find(executionId);
    if (it == m_columnFactLookups.end()) {
        return;
    }
    const ColumnFactLookup lookup = std::move(*it);
    m_columnFactLookups.erase(it);

    // A failed lookup -- usually a role that cannot read the catalog -- leaves
    // the headers as they were. It is not asked again on the next page.
    if (!summary.error.isError()) {
        if (lookup.keys) {
            m_columnFacts.addKeys(lookup.tables, parseResultKeys(lookup.chunks));
        } else {
            m_columnFacts.addTypes(parseResultTypes(lookup.chunks));
        }
    }
    emit columnFactsArrived();
}

quint64 Connection::browsePage(const db::TableQuery& query) {
    const db::BoundStatement statement = db::pg::selectPage(query);
    if (statement.sql.isEmpty()) {
        return 0;
    }
    return executeBound(statement.sql, statement.parameters);
}

db::BoundStatement Connection::selectAllStatement(const db::TableQuery& query) {
    return db::pg::selectAll(query);
}

quint64 Connection::browseCount(const db::TableQuery& query) {
    const db::BoundStatement statement = db::pg::countRows(query);
    if (statement.sql.isEmpty()) {
        return 0;
    }
    return executeMetadataBound(statement.sql, statement.parameters);
}

quint64 Connection::requestDatabases() {
    return executeMetadata(db::pg::introspect::databasesQuery(false));
}

quint64 Connection::requestAllSchemas() {
    return executeMetadata(db::pg::introspect::schemasQuery(true));
}

quint64 Connection::requestCompletionCatalog() {
    return executeMetadata(
        db::pg::introspect::completionQuery(m_config.visibleSchemas, m_config.showSystemSchemas));
}

quint64 Connection::requestSchemas() {
    // Asked of the server rather than filtered afterwards: a connection set to
    // hide the system schemas should not pay to list them.
    return executeMetadata(db::pg::introspect::schemasQuery(m_config.showSystemSchemas));
}

quint64 Connection::requestRelations(const QString& schema) {
    return executeMetadata(db::pg::introspect::relationsQuery(schema, false));
}

quint64 Connection::requestIndexes(const QString& schema, const QString& relation) {
    return executeMetadata(db::pg::introspect::indexesQuery(schema, relation));
}

quint64 Connection::requestConstraints(const QString& schema, const QString& relation) {
    return executeMetadata(db::pg::introspect::constraintsQuery(schema, relation));
}

quint64 Connection::requestTableDefinition(const QString& schema, const QString& relation) {
    return executeMetadata(db::pg::introspect::tableDefinitionQuery(schema, relation));
}

quint64 Connection::requestColumns(const QString& schema, const QString& relation) {
    return executeMetadata(db::pg::introspect::columnsQuery(schema, relation));
}

QString Connection::previewStatement(const QString& schema, const QString& relation) {
    // LIMIT by default: double-clicking a hundred-million-row table should show
    // the shape of the data, not try to fetch all of it.
    return QStringLiteral("SELECT *\n  FROM %1\n LIMIT 500;")
        .arg(db::pg::qualifiedName(schema, relation));
}

void Connection::pumpQueue() {
    if (!m_open || m_running != 0 || m_queue.empty()) {
        return;
    }

    Pending pending = std::move(m_queue.front());
    m_queue.pop_front();

    // Time spent waiting for the session is reported separately from time spent
    // executing. One combined number would make a queued statement look like a
    // slow server.
    pending.request.queueWait = std::chrono::microseconds((nowNs() - pending.queuedAtNs) / 1000);

    m_running = pending.request.executionId;

    db::pg::PgSession* session = m_query;
    const db::ExecuteRequest request = pending.request;
    QMetaObject::invokeMethod(
        session, [session, request] { session->execute(request); }, Qt::QueuedConnection);

    emit executionStarted(m_running);
}

void Connection::cancel(quint64 executionId) {
    // A queued execution is dropped rather than cancelled. The server has never
    // seen it, so there is nothing there to cancel.
    for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
        if (it->request.executionId == executionId) {
            m_queue.erase(it);

            db::CommandSummary summary;
            summary.state = db::ResultState::Cancelled;
            summary.error = core::Error(core::ErrorKind::Cancelled,
                                        QStringLiteral("Removed from the queue before it ran."))
                                .withNextAction(QStringLiteral("Run it again when ready."));
            emit resultFinished(executionId, summary);
            return;
        }
    }

    if (m_running == executionId) {
        db::pg::PgSession* session = m_query;
        QMetaObject::invokeMethod(
            session,
            [session, executionId] { session->cancel(executionId); },
            Qt::QueuedConnection);
    }
}

void Connection::finishExecution(quint64 executionId, const db::CommandSummary& summary) {
    advanceEdit(executionId, summary);
    advanceImport(executionId, summary);

    if (m_running == executionId) {
        m_running = 0;
    }
    if (m_metadataRunning == executionId) {
        m_metadataRunning = 0;
    }
    emit resultFinished(executionId, summary);
    pumpQueue();
    pumpMetadataQueue();
}

} // namespace bazashi::app
