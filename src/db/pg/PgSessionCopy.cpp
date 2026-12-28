// SPDX-License-Identifier: GPL-3.0-or-later
//
// COPY ... FROM STDIN. An import used to send its rows as multi-row INSERTs,
// one round trip and one parse-and-plan per batch; COPY streams the whole file
// through one statement. The session only moves bytes: what goes in them, and
// the transaction around them, belong to the caller.

#include <QThread>

#include <utility>

#include "db/pg/PgError.h"
#include "db/pg/PgRows.h"
#include "db/pg/PgSession.h"

namespace bazashi::db::pg {
namespace {

core::Error copyProtocolError(const QString& message) {
    return core::Error(core::ErrorKind::Protocol, message)
        .withNextAction(QStringLiteral("Nothing was imported: the connection was closed, and the "
                                       "server rolls back an open transaction when that happens."));
}

} // namespace

void PgSession::runCopy(quint64 copyId, const QByteArray& sql) {
    Q_ASSERT(thread() == QThread::currentThread());

    if (!m_conn || m_state != State::Idle || m_job != Job::None) {
        CommandSummary summary;
        summary.state = ResultState::Failed;
        summary.error =
            core::Error(core::ErrorKind::Internal,
                        QStringLiteral("The connection is busy with another statement."))
                .withNextAction(QStringLiteral("Import again when it has finished."));
        emit copyFinished(copyId, summary);
        return;
    }

    m_copy.emplace();
    m_copy->id = copyId;
    m_copy->timer.start();
    m_job = Job::Copy;
    setState(State::ReadingResults);

    // The extended protocol, as everywhere else: one statement, no more.
    if (PQsendQueryParams(
            m_conn.get(), sql.constData(), 0, nullptr, nullptr, nullptr, nullptr, 0) == 0) {
        copyAbandon(errorFromConnection(m_conn.get(), QStringLiteral("while starting the import")));
        return;
    }
    copyPump();
}

void PgSession::appendCopyData(quint64 copyId, QByteArray data) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!m_copy || m_copy->id != copyId || m_copy->inputEnded) {
        return;
    }
    m_copy->dataRequested = false;
    if (!data.isEmpty()) {
        m_copy->queued.push_back(std::move(data));
    }
    copyPump();
}

void PgSession::endCopyInput(quint64 copyId, const QString& failure) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!m_copy || m_copy->id != copyId || m_copy->inputEnded) {
        return;
    }
    m_copy->inputEnded = true;
    m_copy->dataRequested = false;
    m_copy->failure = failure.toUtf8();
    copyPump();
}

void PgSession::copyPump() {
    disarm(m_main);
    m_continuationScheduled = false;
    if (!m_copy || !m_conn) {
        return;
    }
    if (PQconsumeInput(m_conn.get()) == 0) {
        copyAbandon(
            errorFromConnection(m_conn.get(), QStringLiteral("while reading from the server")));
        return;
    }

    switch (m_copy->phase) {
    case CopyState::Phase::Starting:
        if (!copyStart()) {
            return;
        }
        if (!m_copy || m_copy->phase != CopyState::Phase::Sending) {
            return;
        }
        [[fallthrough]];
    case CopyState::Phase::Sending:
        if (!copySend()) {
            return;
        }
        if (!m_copy || m_copy->phase != CopyState::Phase::Reading) {
            return;
        }
        [[fallthrough]];
    case CopyState::Phase::Reading:
        copyRead();
        return;
    }
}

bool PgSession::copyStart() {
    if (!m_copy) {
        return false;
    }
    CopyState& copy = *m_copy;
    const int flushed = PQflush(m_conn.get());
    if (flushed < 0) {
        copyAbandon(errorFromConnection(m_conn.get(), QStringLiteral("while starting the import")));
        return false;
    }
    if (flushed == 1) {
        armReadWrite(m_main);
        return false;
    }
    int results = 0;
    while (PQisBusy(m_conn.get()) == 0) {
        if (++results > kMaxRowsPerActivation) {
            scheduleContinuation();
            return false;
        }
        PgResultPtr result(PQgetResult(m_conn.get()));
        if (!result) {
            // The statement ended without ever asking for data: it failed --
            // no such table, no permission, a read-only transaction.
            copyFinish();
            return false;
        }
        const ExecStatusType status = PQresultStatus(result.get());
        if (status == PGRES_COPY_IN) {
            copy.phase = CopyState::Phase::Sending;
            return true;
        }
        if (isCopyStatus(status)) {
            copyAbandon(copyProtocolError(
                QStringLiteral("The server answered an import by sending data.")));
            return false;
        }
        if (!copy.error.isError()) {
            copy.error = status == PGRES_FATAL_ERROR
                             ? errorFromResult(result.get())
                             : core::Error(core::ErrorKind::Protocol,
                                           QStringLiteral("The server did not start the import."));
        }
    }
    armRead(m_main);
    return false;
}

bool PgSession::copySend() {
    if (!m_copy) {
        return false;
    }
    CopyState& copy = *m_copy;
    while (!copy.queued.empty()) {
        const QByteArray& block = copy.queued.front();
        const int put =
            PQputCopyData(m_conn.get(), block.constData(), static_cast<int>(block.size()));
        if (put < 0) {
            copyAbandon(errorFromConnection(m_conn.get(), QStringLiteral("while importing")));
            return false;
        }
        if (put == 0) {
            // libpq's buffer is full and the socket is not ready: wait for it.
            armReadWrite(m_main);
            return false;
        }
        copy.queued.pop_front();
    }

    if (copy.inputEnded) {
        const int ended =
            PQputCopyEnd(m_conn.get(), copy.failure.isEmpty() ? nullptr : copy.failure.constData());
        if (ended < 0) {
            copyAbandon(errorFromConnection(m_conn.get(), QStringLiteral("while importing")));
            return false;
        }
        if (ended == 0) {
            armReadWrite(m_main);
            return false;
        }
        copy.phase = CopyState::Phase::Reading;
    }

    const int flushed = PQflush(m_conn.get());
    if (flushed < 0) {
        copyAbandon(errorFromConnection(m_conn.get(), QStringLiteral("while importing")));
        return false;
    }
    if (flushed == 1) {
        armReadWrite(m_main);
        return false;
    }
    if (copy.phase == CopyState::Phase::Reading) {
        return true;
    }

    // Everything sent has reached the socket. Asking for the next block only
    // now is the whole of the flow control.
    if (!copy.dataRequested) {
        copy.dataRequested = true;
        emit copyWantsData(copy.id);
    }
    // Read-armed meanwhile, so a dropped connection is noticed while the
    // caller is still preparing the next block.
    if (m_copy) {
        armRead(m_main);
    }
    return false;
}

void PgSession::copyRead() {
    if (!m_copy) {
        return;
    }
    // Bound once: everything below that ends the COPY returns at once, so the
    // reference never outlives the state.
    CopyState& copy = *m_copy;
    int results = 0;
    while (PQisBusy(m_conn.get()) == 0) {
        if (++results > kMaxRowsPerActivation) {
            scheduleContinuation();
            return;
        }
        PgResultPtr result(PQgetResult(m_conn.get()));
        if (!result) {
            copyFinish();
            return;
        }
        const ExecStatusType status = PQresultStatus(result.get());
        if (status == PGRES_COMMAND_OK) {
            const char* tag = PQcmdStatus(result.get());
            copy.commandTag = QString::fromUtf8(tag != nullptr ? tag : "");
            const char* tuples = PQcmdTuples(result.get());
            bool ok = false;
            const long long count = QByteArray(tuples != nullptr ? tuples : "").toLongLong(&ok);
            copy.affectedRows = ok ? count : -1;
        } else if (isCopyStatus(status)) {
            // Still copying, either way, after the end was sent: libpq and
            // the server disagree, and going round again would spin.
            copyAbandon(copyProtocolError(QStringLiteral("The import did not end.")));
            return;
        } else if (!copy.error.isError()) {
            copy.error = status == PGRES_FATAL_ERROR
                             ? errorFromResult(result.get())
                             : copyProtocolError(QStringLiteral("Unexpected answer to an import."));
        }
    }
    if (PQstatus(m_conn.get()) == CONNECTION_BAD) {
        copyAbandon(errorFromConnection(m_conn.get(), QStringLiteral("while importing")));
        return;
    }
    armRead(m_main);
}

void PgSession::copyFinish() {
    if (!m_copy) {
        return;
    }
    CopyState copy = std::move(*m_copy);
    m_copy.reset();
    m_job = Job::None;
    disarm(m_main);
    m_transactionState = readTransactionState();
    setState(State::Idle);

    CommandSummary summary;
    summary.error = copy.error;
    summary.state = copy.error.isError() ? ResultState::Failed : ResultState::Complete;
    summary.commandTag = copy.commandTag;
    summary.affectedRows = copy.affectedRows;
    summary.transactionState = m_transactionState;
    summary.execution = std::chrono::microseconds(copy.timer.nsecsElapsed() / 1000);
    summary.totalElapsed = summary.execution;
    emit copyFinished(copy.id, summary);
}

void PgSession::copyAbandon(const core::Error& error) {
    if (!m_copy) {
        return;
    }
    const quint64 copyId = m_copy->id;
    CommandSummary summary;
    summary.state = ResultState::Failed;
    summary.error = m_copy->error.isError() ? m_copy->error : error;
    summary.transactionState = TransactionState::Unknown;
    summary.execution = std::chrono::microseconds(m_copy->timer.nsecsElapsed() / 1000);
    summary.totalElapsed = summary.execution;

    // A COPY cannot be left halfway on a connection that is kept: closing it
    // is the one exit that is certain, and the server rolls the transaction
    // back when it goes.
    m_copy.reset();
    m_job = Job::None;
    teardown();
    setState(State::Failed);
    emit copyFinished(copyId, summary);
    // The session is gone either way, and the connection has to say so.
    emit lost(summary.error);
}

} // namespace bazashi::db::pg
