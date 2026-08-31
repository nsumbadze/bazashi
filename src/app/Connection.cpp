// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Connection.h"

#include <QElapsedTimer>
#include <QThread>

#include <utility>

#include "app/DbIoPool.h"
#include "db/pg/PgIdentifier.h"
#include "db/pg/PgIntrospect.h"
#include "db/pg/PgSession.h"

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
    m_query = createSession(DbIoPool::shared().nextThread());
    m_metadata = createSession(DbIoPool::shared().nextThread());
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

db::pg::PgSession* Connection::createSession(QThread* thread) {
    auto* session = new db::pg::PgSession;
    if (thread != nullptr) {
        session->moveToThread(thread);
    }
    wireSession(session);
    return session;
}

void Connection::wireSession(db::pg::PgSession* session) {
    connect(
        session, &db::pg::PgSession::opened, this, [this](const db::Capabilities& capabilities) {
            m_capabilities = capabilities;
            if (++m_openedSessions == 2 && !m_openFailed) {
                m_open = true;
                emit opened();
                pumpQueue();
            }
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
            [this](quint64 id, const db::ResultChunkPtr& chunk) { emit rowsChunk(id, chunk); });

    connect(
        session,
        &db::pg::PgSession::resultFinished,
        this,
        [this](quint64 id, const db::CommandSummary& summary) { finishExecution(id, summary); });
}

void Connection::open(const QString& password) {
    m_openedSessions = 0;
    m_openFailed = false;
    m_open = false;

    for (db::pg::PgSession* session : {m_query, m_metadata}) {
        const db::ConnectionConfig config = m_config;
        QMetaObject::invokeMethod(
            session,
            [session, config, password] { session->open(config, password); },
            Qt::QueuedConnection);
    }
}

void Connection::close() {
    m_queue.clear();
    m_running = 0;
    m_open = false;
    m_openedSessions = 0;

    for (db::pg::PgSession* session : {m_query, m_metadata}) {
        QMetaObject::invokeMethod(session, [session] { session->close(); }, Qt::QueuedConnection);
    }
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

quint64 Connection::executeMetadata(const QString& sql) {
    db::ExecuteRequest request;
    request.executionId = m_nextExecutionId++;
    request.sql = sql.toUtf8();
    request.span.submittedText = sql;
    request.span.editorLengthUtf16 = static_cast<int>(sql.size());

    const quint64 executionId = request.executionId;
    db::pg::PgSession* session = m_metadata;
    QMetaObject::invokeMethod(
        session, [session, request] { session->execute(request); }, Qt::QueuedConnection);
    return executionId;
}

quint64 Connection::requestSchemas() {
    return executeMetadata(db::pg::introspect::schemasQuery(false));
}

quint64 Connection::requestRelations(const QString& schema) {
    return executeMetadata(db::pg::introspect::relationsQuery(schema, false));
}

quint64 Connection::requestColumns(const QString& schema, const QString& relation) {
    return executeMetadata(db::pg::introspect::columnsQuery(schema, relation));
}

QString Connection::previewStatement(const QString& schema, const QString& relation) {
    // LIMIT by default: double-clicking a hundred-million-row table should show
    // the shape of the data, not try to fetch all of it.
    return QStringLiteral("SELECT *\n  FROM %1\n LIMIT 200;")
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
    if (m_running == executionId) {
        m_running = 0;
    }
    emit resultFinished(executionId, summary);
    pumpQueue();
}

} // namespace bazashi::app
