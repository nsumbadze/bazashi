// SPDX-License-Identifier: GPL-3.0-or-later
//
// Running a script through a libpq pipeline. The rest of PgSession runs one
// statement per round trip; a 200,000-statement file over a 2 ms link would
// spend more than six minutes waiting on the network alone that way. Here
// statements are sent in windows ending with a pipeline sync, and results are
// read as they arrive while the next window is already on its way.
//
// See docs/adr/0014 for why a run gets a session of its own.

#include <QThread>

#include <algorithm>
#include <utility>

#include "db/pg/PgError.h"
#include "db/pg/PgRows.h"
#include "db/pg/PgScriptState.h"
#include "db/pg/PgSession.h"

namespace bazashi::db::pg {
namespace {

using Sent = PgScriptState::Sent;

/// The reader is asked for more when less than this is queued. One batch is up
/// to a mebibyte, so a queue this deep keeps the pipeline fed while the reader
/// splits the next one.
constexpr std::size_t kInputLowWater = std::size_t{2} * 1024U * 1024U;

/// Results handled in one pass before yielding to the event loop, so that a
/// cancel, a progress tick and the other sessions on this thread all get a
/// turn.
constexpr int kMaxResultsPerActivation = 2000;
/// How long a cancel is given before it is sent again; see scriptOnTick.
constexpr qint64 kCancelRepeatMs = 250;

const char* commandStatus(const PGresult* result) {
    return PQcmdStatus(const_cast<PGresult*>(result));
}

qint64 affectedRows(const PGresult* result) {
    const char* tuples = PQcmdTuples(const_cast<PGresult*>(result));
    if (tuples == nullptr || *tuples == '\0') {
        return -1;
    }
    bool ok = false;
    const qint64 value = QByteArray(tuples).toLongLong(&ok);
    return ok ? value : -1;
}

/// Whether a result is the last one for its statement. Rows arrive as any
/// number of chunks before a terminal result; everything else is terminal.
bool isTerminal(ExecStatusType status) {
    switch (status) {
#if BAZASHI_LIBPQ_CHUNK_MODE
    case PGRES_TUPLES_CHUNK:
#endif
    case PGRES_SINGLE_TUPLE:
        return false;
    default:
        return true;
    }
}

bool isCopy(ExecStatusType status) {
    return status == PGRES_COPY_IN || status == PGRES_COPY_OUT || status == PGRES_COPY_BOTH;
}

void markTransactionEnded(PgScriptState& run) {
    run.transactionEnded = true;
    run.stopSending = true;
    run.error =
        core::Error(core::ErrorKind::Internal,
                    QStringLiteral("The transaction ended partway through the script. Statements "
                                   "after that point may have been saved."))
            .withNextAction(QStringLiteral("Check the data on the server. Please report the "
                                           "script: it should have been refused before it ran."));
}

core::Error protocolError(const QString& message) {
    return core::Error(core::ErrorKind::Protocol, message)
        .withNextAction(QStringLiteral("Nothing was saved: the connection was closed, and the "
                                       "server rolls back an open transaction when that happens."));
}

} // namespace

// --- entry points ----------------------------------------------------------

void PgSession::runScript(bazashi::db::ScriptRunRequest request) {
    Q_ASSERT(thread() == QThread::currentThread());

    const auto refuse = [this, &request](core::Error error) {
        ScriptSummary summary;
        summary.outcome = ScriptOutcome::NotRun;
        summary.error = std::move(error);
        emit scriptFinished(request.runId, summary);
    };

    if (!m_conn || m_state != State::Idle || m_job != Job::None) {
        refuse(core::Error(core::ErrorKind::Internal,
                           QStringLiteral("The script session is not ready."))
                   .withNextAction(QStringLiteral("Run the script again.")));
        return;
    }
    if (PQenterPipelineMode(m_conn.get()) == 0) {
        refuse(errorFromConnection(m_conn.get(), QStringLiteral("while starting the script")));
        return;
    }

    m_script = std::make_unique<PgScriptState>();
    m_script->request = request;
    m_script->timer.start();
    m_job = Job::Script;
    setState(State::ReadingResults);
    // Without a receiver of its own, libpq prints every notice to stderr --
    // where nobody running a script would look, and where a migration that
    // warns a thousand times would bury everything else.
    m_previousNoticeReceiver = PQsetNoticeReceiver(m_conn.get(), &PgSession::scriptOnNotice, this);

    // A read-only connection opens a read-only transaction and then takes a
    // snapshot. After the first query, PostgreSQL refuses `SET TRANSACTION
    // READ WRITE` with 25001, so a script cannot upgrade its own transaction
    // the way an interactive one could -- which is why a run needs no per-
    // statement re-assertion. See docs/adr/0014.
    if (m_config.readOnly) {
        if (!scriptSend(QByteArrayLiteral("BEGIN READ ONLY"), static_cast<int>(Sent::Begin)) ||
            !scriptSend(QByteArrayLiteral("SELECT 1"), static_cast<int>(Sent::Snapshot))) {
            return;
        }
    } else if (!scriptSend(QByteArrayLiteral("BEGIN"), static_cast<int>(Sent::Begin))) {
        return;
    }

    m_scriptTick.start();
    scriptPump();
}

void PgSession::appendScriptStatements(quint64 runId, bazashi::db::ScriptStatements statements) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!m_script || m_script->request.runId != runId) {
        return;
    }
    PgScriptState& run = *m_script;
    run.inputRequested = false;
    if (run.stopSending || run.inputEnded) {
        return;
    }
    for (core::sql::ScriptStatement& statement : statements) {
        run.queuedBytes += static_cast<std::size_t>(statement.text.size());
        run.queued.push_back(std::move(statement));
    }
    scriptPump();
}

void PgSession::endScriptInput(quint64 runId) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!m_script || m_script->request.runId != runId) {
        return;
    }
    m_script->inputEnded = true;
    m_script->inputRequested = false;
    scriptPump();
}

void PgSession::cancelScript(quint64 runId) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!m_script || m_script->request.runId != runId || m_script->cancelRequested ||
        m_script->phase == PgScriptState::Phase::Ending) {
        return;
    }
    PgScriptState& run = *m_script;
    run.cancelRequested = true;
    run.stopSending = true;
    if (!run.error.isError()) {
        run.error =
            core::Error(core::ErrorKind::Cancelled, QStringLiteral("The script was cancelled."))
                .withNextAction(QStringLiteral("Nothing was saved."));
    }
    if (!run.inFlight.empty()) {
        scriptRequestServerCancel();
    }
    if (m_script) {
        scriptPump();
    }
}

void PgSession::scriptRequestServerCancel() {
    if (!m_script || m_script->cancelDispatchPending) {
        return;
    }
    m_script->cancelDispatchPending = true;
    m_script->cancelSentAt.start();
    m_cancelDeadline.start();
    setState(State::Cancelling);
    dispatchCancel();
}

void PgSession::scriptOnTick() {
    scriptEmitProgress();
    if (!m_script) {
        return;
    }
    // One cancel is not enough. PostgreSQL acts on a cancel only while the
    // backend is executing; one that arrives while it waits for the next
    // pipeline window is dropped, and that window -- already sent -- then runs
    // to the end. Seen on CI: a pg_sleep(30) behind five INSERTs ran its full
    // thirty seconds. Repeating is harmless: an idle backend ignores it.
    const PgScriptState& run = *m_script;
    const bool statementsInFlight = std::ranges::any_of(
        run.inFlight, [](const auto& item) { return item.kind == PgScriptState::Sent::Statement; });
    if (run.cancelRequested && run.phase == PgScriptState::Phase::Running &&
        !run.cancelDispatchPending && statementsInFlight && run.cancelSentAt.isValid() &&
        run.cancelSentAt.elapsed() >= kCancelRepeatMs) {
        scriptRequestServerCancel();
    }
}

void PgSession::scriptOnNotice(void* session, const PGresult* notice) {
    // Called from inside libpq -- PQisBusy, PQgetResult -- on this session's
    // thread. It records and returns: calling back into libpq from here is not
    // allowed, and nothing here may block.
    auto* self = static_cast<PgSession*>(session);
    if (self == nullptr || !self->m_script || notice == nullptr) {
        return;
    }
    PgScriptState& run = *self->m_script;

    // The untranslated severity, so that WARNING is recognised whatever
    // language the server speaks. Servers before 9.6 send only the translated
    // one.
    const char* severity = PQresultErrorField(notice, PG_DIAG_SEVERITY_NONLOCALIZED);
    if (severity == nullptr) {
        severity = PQresultErrorField(notice, PG_DIAG_SEVERITY);
    }
    const char* message = PQresultErrorField(notice, PG_DIAG_MESSAGE_PRIMARY);
    if (message == nullptr) {
        message = PQresultErrorMessage(notice);
    }

    // A notice comes before the result of the statement that raised it, and
    // libpq parses no further than one finished result ahead, so the
    // statement at the front of the queue is the one running. Anything else
    // at the front -- BEGIN, a sync, COMMIT -- has no line in the file.
    qint64 line = 0;
    if (!run.inFlight.empty() && run.inFlight.front().kind == Sent::Statement) {
        line = run.inFlight.front().statement.firstLine;
    }
    run.notices.append(QString::fromUtf8(severity != nullptr ? severity : ""),
                       QString::fromUtf8(message != nullptr ? message : ""),
                       line);
}

void PgSession::scriptRestoreNoticeReceiver() {
    if (m_conn && m_previousNoticeReceiver != nullptr) {
        // libpq's default receiver ignores its argument.
        (void)PQsetNoticeReceiver(m_conn.get(), m_previousNoticeReceiver, nullptr);
    }
    m_previousNoticeReceiver = nullptr;
}

// --- the pump --------------------------------------------------------------

void PgSession::scriptPump() {
    disarm(m_main);
    m_continuationScheduled = false;
    if (!m_script || !m_conn) {
        return;
    }

    if (PQconsumeInput(m_conn.get()) == 0) {
        scriptAbandon(
            errorFromConnection(m_conn.get(), QStringLiteral("while reading from the server")));
        return;
    }

    bool yielded = false;
    if (!scriptReadResults(yielded)) {
        return;
    }

    scriptSendMore();
    if (!m_script) {
        return;
    }
    scriptMaybeEnd();
    if (!m_script) {
        return;
    }

    PgScriptState& run = *m_script;
    if (!run.inputEnded && !run.inputRequested && !run.stopSending &&
        run.queuedBytes < kInputLowWater) {
        run.inputRequested = true;
        emit scriptWantsInput(run.request.runId);
    }

    const int flushed = PQflush(m_conn.get());
    if (flushed < 0) {
        scriptAbandon(
            errorFromConnection(m_conn.get(), QStringLiteral("while sending the script")));
        return;
    }
    if (yielded) {
        scheduleContinuation();
    }
    if (flushed == 1) {
        // Output still buffered. Reading matters as much as writing here: a
        // server whose results go unread stops reading in turn, and both ends
        // would wait forever.
        armReadWrite(m_main);
    } else if (!m_script->inFlight.empty()) {
        armRead(m_main);
    }
}

bool PgSession::scriptReadResults(bool& yielded) {
    int processed = 0;
    int nullsInARow = 0;
    // PQgetResult only after PQisBusy says it will not wait: on a busy
    // connection it blocks even in non-blocking mode, and other sessions
    // share this thread.
    while (m_script && m_conn && PQisBusy(m_conn.get()) == 0) {
        if (processed++ >= kMaxResultsPerActivation) {
            yielded = true;
            return true;
        }
        PgResultPtr result(PQgetResult(m_conn.get()));
        if (!result) {
            // The end of one command's results, and the moment the next one
            // becomes current -- the only time its row mode can be chosen.
            // Two in a row means the queue is empty; going round again would
            // spin.
            if (m_script->inFlight.empty() || ++nullsInARow >= 2) {
                break;
            }
            scriptSelectRowMode();
            continue;
        }
        nullsInARow = 0;
        scriptOnResult(std::move(result));
    }
    if (m_script && m_conn && PQstatus(m_conn.get()) == CONNECTION_BAD) {
        scriptAbandon(errorFromConnection(m_conn.get(), QStringLiteral("during the script")));
    }
    return m_script != nullptr;
}

void PgSession::scriptSelectRowMode() {
    // libpq applies the mode to whichever command is current, and a command
    // becomes current either when it is sent into an empty pipeline or when
    // the one before it finishes. This is called at all of those points; at
    // any other moment libpq refuses and returns 0, which is harmless.
    //
    // Without it, a SELECT of ten million rows inside a script would be held
    // in libpq's memory in full before the first row could be discarded.
#if BAZASHI_LIBPQ_CHUNK_MODE
    if (m_capabilities.chunkedRows) {
        (void)PQsetChunkedRowsMode(m_conn.get(), m_script->request.chunkRows);
    }
#else
    (void)PQsetSingleRowMode(m_conn.get());
#endif
}

// --- sending ---------------------------------------------------------------

bool PgSession::scriptSend(const QByteArray& sql, int kind) {
    // The extended protocol, as everywhere else in bazashi: PostgreSQL rejects
    // multi-statement text there, so a splitter bug cannot run two statements
    // where one was meant. See docs/adr/0009.
    if (PQsendQueryParams(
            m_conn.get(), sql.constData(), 0, nullptr, nullptr, nullptr, nullptr, 0) == 0) {
        scriptAbandon(
            errorFromConnection(m_conn.get(), QStringLiteral("while sending the script")));
        return false;
    }
    m_script->inFlight.push_back(
        PgScriptState::InFlight{.kind = static_cast<Sent>(kind), .statement = {}});
    ++m_script->windowItems;
    scriptSelectRowMode();
    return true;
}

bool PgSession::scriptSync() {
    if (PQpipelineSync(m_conn.get()) == 0) {
        scriptAbandon(
            errorFromConnection(m_conn.get(), QStringLiteral("while sending the script")));
        return false;
    }
    PgScriptState& run = *m_script;
    run.inFlight.push_back(PgScriptState::InFlight{.kind = Sent::Sync, .statement = {}});
    ++run.syncsInFlight;
    run.windowItems = 0;
    run.windowStatements = 0;
    run.windowBytes = 0;
    return true;
}

void PgSession::scriptSendMore() {
    PgScriptState& run = *m_script;
    if (run.stopSending || run.phase != PgScriptState::Phase::Running) {
        return;
    }

    const int windowLimit = run.transactionConfirmed ? std::max(1, run.request.windowsInFlight) : 1;
    while (!run.queued.empty() && run.syncsInFlight < windowLimit) {
        core::sql::ScriptStatement statement = std::move(run.queued.front());
        run.queued.pop_front();
        run.queuedBytes -= static_cast<std::size_t>(statement.text.size());

        // The splitter refuses these, and libpq would cut the statement off at
        // the NUL. Checked again here because the cost of being wrong is a
        // statement with its WHERE clause missing.
        if (statement.text.contains('\0')) {
            run.error = core::Error(core::ErrorKind::Internal,
                                    QStringLiteral("A statement contains a NUL byte."))
                            .withNextAction(QStringLiteral("Remove it from the file."));
            run.failure = ScriptFailure{.ordinal = statement.ordinal,
                                        .line = statement.firstLine,
                                        .statement = statement.text};
            run.stopSending = true;
            return;
        }

        if (PQsendQueryParams(m_conn.get(),
                              statement.text.constData(),
                              0,
                              nullptr,
                              nullptr,
                              nullptr,
                              nullptr,
                              0) == 0) {
            scriptAbandon(
                errorFromConnection(m_conn.get(), QStringLiteral("while sending the script")));
            return;
        }
        scriptSelectRowMode();
        ++run.sent;
        ++run.windowItems;
        ++run.windowStatements;
        run.windowBytes += static_cast<std::size_t>(statement.text.size());
        run.inFlight.push_back(
            PgScriptState::InFlight{.kind = Sent::Statement, .statement = std::move(statement)});

        if ((run.windowStatements >= run.request.windowStatements ||
             run.windowBytes >= run.request.windowBytes) &&
            !scriptSync()) {
            return;
        }
    }

    // The first statement is reported at once rather than at the next tick:
    // "it has started" is the one update nobody should wait for.
    if (run.reportedSent <= 0 && run.sent > 0) {
        scriptEmitProgress();
    }

    // A partial window goes as soon as there is nothing queued to fill it. The
    // server sends nothing back before a sync, so holding it would stall the
    // run whenever the reader is a moment behind.
    if (run.windowItems > 0 && run.queued.empty()) {
        (void)scriptSync();
    }
}

void PgSession::scriptMaybeEnd() {
    PgScriptState& run = *m_script;
    if (run.phase != PgScriptState::Phase::Running) {
        return;
    }
    const bool noMoreStatements = run.stopSending || (run.inputEnded && run.queued.empty());
    if (!noMoreStatements) {
        return;
    }
    if (run.windowItems > 0 && !scriptSync()) {
        return;
    }
    // Everything sent must be answered first, and a cancel must have finished
    // being delivered: a late cancel would otherwise land on the ROLLBACK.
    if (!run.inFlight.empty() || run.cancelDispatchPending) {
        return;
    }

    // Nothing is in flight, so this is the server's last word rather than
    // libpq's "busy" (see scriptOnSync).
    const PGTransactionStatusType transaction = PQtransactionStatus(m_conn.get());
    if (transaction == PQTRANS_IDLE) {
        if (!run.beginFailed && !run.transactionEnded) {
            markTransactionEnded(run);
        }
        // Nothing to end.
        scriptFinish(true);
        return;
    }

    const bool commit = run.request.mode == ScriptMode::Commit && !run.error.isError() &&
                        !run.cancelRequested && transaction == PQTRANS_INTRANS;
    run.phase = PgScriptState::Phase::Ending;
    const Sent ending = commit ? Sent::Commit : Sent::Rollback;
    run.endSent = ending;
    setState(State::ReadingResults);
    if (!scriptSend(commit ? QByteArrayLiteral("COMMIT") : QByteArrayLiteral("ROLLBACK"),
                    static_cast<int>(ending))) {
        return;
    }
    (void)scriptSync();
}

// --- results ---------------------------------------------------------------

void PgSession::scriptOnResult(PgResultPtr result) {
    PgScriptState& run = *m_script;
    const ExecStatusType status = PQresultStatus(result.get());

    if (run.inFlight.empty()) {
        scriptAbandon(protocolError(QStringLiteral("The server answered a command that was "
                                                   "never sent.")));
        return;
    }

    if (run.inFlight.front().kind == Sent::Sync) {
        if (status != PGRES_PIPELINE_SYNC) {
            scriptAbandon(protocolError(QStringLiteral("Lost track of the pipeline: expected "
                                                       "the end of a window.")));
            return;
        }
        run.inFlight.pop_front();
        --run.syncsInFlight;
        scriptSelectRowMode();
        scriptOnSync();
        return;
    }
    if (status == PGRES_PIPELINE_SYNC) {
        scriptAbandon(protocolError(QStringLiteral("Lost track of the pipeline: a window ended "
                                                   "early.")));
        return;
    }

    if (isCopy(status)) {
        // COPY ... FROM STDIN needs the data psql would have read from the
        // lines after it, and a pipeline cannot carry the COPY sub-protocol
        // anyway. Closing the connection is the clean way out of the middle
        // of one, and the server rolls the transaction back when it goes.
        const PgScriptState::InFlight& entry = run.inFlight.front();
        if (entry.kind == Sent::Statement && !run.failure) {
            run.failure = ScriptFailure{.ordinal = entry.statement.ordinal,
                                        .line = entry.statement.firstLine,
                                        .statement = entry.statement.text};
        }
        if (!run.error.isError()) {
            run.error = core::Error(core::ErrorKind::Protocol,
                                    QStringLiteral("COPY to or from the client cannot run "
                                                   "inside a script."))
                            .withNextAction(QStringLiteral(
                                "Use Import for client data, or COPY with a server-side file."));
        }
        // A copy: the run, and its error with it, is gone before scriptAbandon
        // has finished with the argument.
        scriptAbandon(core::Error(run.error));
        return;
    }

    if (!isTerminal(status)) {
        if (run.inFlight.front().kind == Sent::Statement) {
            scriptCollectRows(run.inFlight.front().statement, result.get());
        }
        return;
    }

    PgScriptState::InFlight entry = std::move(run.inFlight.front());
    run.inFlight.pop_front();

    switch (entry.kind) {
    case Sent::Begin:
    case Sent::Snapshot:
        if (status == PGRES_FATAL_ERROR) {
            run.beginFailed = true;
            run.stopSending = true;
            if (!run.error.isError()) {
                run.error = errorFromResult(result.get());
            }
        }
        return;
    case Sent::Statement:
        scriptStatementDone(entry.statement, result.get());
        return;
    case Sent::Commit:
        if (status == PGRES_COMMAND_OK) {
            // A COMMIT of a failed transaction succeeds and says ROLLBACK.
            // Nothing is sent after a failure, so this should not happen --
            // but the tag is what the server did, and the tag is checked.
            run.commitConfirmed = qstrcmp(commandStatus(result.get()), "COMMIT") == 0;
            if (!run.commitConfirmed) {
                run.endFailed = true;
                run.error = core::Error(core::ErrorKind::Server,
                                        QStringLiteral("The server rolled the transaction back "
                                                       "instead of committing it."))
                                .withNextAction(QStringLiteral("Nothing was saved."));
            }
        } else if (PQstatus(m_conn.get()) == CONNECTION_BAD ||
                   PQresultErrorField(result.get(), PG_DIAG_SQLSTATE) == nullptr) {
            // libpq's own error for a connection that died under the COMMIT.
            // The server may have committed before it went, so this is left
            // undecided; the loss path reports it as unknown, which it is.
        } else {
            // A deferred constraint is checked here, at COMMIT, and fails the
            // whole run with no statement of its own to blame.
            run.endFailed = true;
            run.error = errorFromResult(result.get());
        }
        return;
    case Sent::Rollback:
        if (status != PGRES_COMMAND_OK) {
            run.endFailed = true;
        }
        return;
    case Sent::Sync:
        return;
    }
}

void PgSession::scriptCollectRows(const core::sql::ScriptStatement& statement,
                                  const PGresult* result) {
    PgScriptState& run = *m_script;
    // Bound once and never re-read: clang-tidy 18's optional-access analysis
    // loses track of an optional across a branch, where newer versions do not.
    const bool first = !run.current.has_value();
    db::ScriptResult& current = first ? run.current.emplace() : *run.current;
    if (first) {
        current.ordinal = statement.ordinal;
        current.line = statement.firstLine;
        current.statementHead = db::statementHead(statement.text);
        current.statementCut = current.statementHead.size() < statement.text.size();
        current.columns = columnsOf(result);
        run.accounting = {};
        run.rowsSeen = 0;
    }
    const int rows = PQntuples(result);
    run.rowsSeen += static_cast<quint64>(rows);
    if (current.truncated || rows == 0) {
        return;
    }

    // convertRows takes a non-const result for libpq's sake; it reads only.
    auto* mutableResult = const_cast<PGresult*>(result);
    int row = 0;
    while (row < rows) {
        ConvertedRows converted = convertRows(
            mutableResult, row, run.request.selectLimits, run.accounting, m_memoryBudget);
        if (converted.chunk) {
            run.accounting.rowsDelivered += static_cast<quint64>(converted.rows);
            run.accounting.bytesDelivered += converted.storageBytes;
            current.rowsKept += static_cast<quint64>(converted.rows);
            current.chunks.push_back(std::move(converted.chunk));
        }
        if (!converted.limitReason.isEmpty()) {
            // The rest of this statement's rows are read and dropped. They
            // cannot be skipped: the server has already sent them.
            current.truncated = true;
            return;
        }
        if (converted.rows == 0) {
            return;
        }
    }
}

void PgSession::scriptStatementDone(const core::sql::ScriptStatement& statement,
                                    const PGresult* result) {
    PgScriptState& run = *m_script;
    const ExecStatusType status = PQresultStatus(result);

    switch (status) {
    case PGRES_TUPLES_OK: {
        // Rows on the terminal result: all of them when no row mode took
        // effect, none in chunked or single-row mode.
        scriptCollectRows(statement, result);
        const QString verb = core::ScriptLog::verbFromTag(commandStatus(result));
        run.log.append(verb.isEmpty() ? QStringLiteral("SELECT") : verb,
                       static_cast<qint64>(run.rowsSeen),
                       statement.firstLine);
        if (run.current) {
            run.finished.push_back(*std::move(run.current));
            // Dropping the oldest returns its rows to the shared budget.
            while (std::cmp_greater(run.finished.size(), std::max(0, run.request.keptResults))) {
                run.finished.pop_front();
                ++run.finishedDropped;
            }
        }
        run.current.reset();
        ++run.done;
        return;
    }
    case PGRES_COMMAND_OK:
        run.log.append(core::ScriptLog::verbFromTag(commandStatus(result)),
                       affectedRows(result),
                       statement.firstLine);
        ++run.done;
        return;
    case PGRES_EMPTY_QUERY:
        ++run.done;
        return;
    case PGRES_PIPELINE_ABORTED:
        // Skipped by the server after an earlier error in the same window.
        run.current.reset();
        return;
    default:
        break;
    }

    // An error. The first one is the run's; the statement it belongs to is
    // the one text the run keeps.
    run.current.reset();
    run.stopSending = true;
    if (!run.failure) {
        const char* position = PQresultErrorField(result, PG_DIAG_STATEMENT_POSITION);
        const int characterPosition = position != nullptr ? QByteArray(position).toInt() : 0;
        run.failure = ScriptFailure{.ordinal = statement.ordinal,
                                    .line = core::sql::lineOfPosition(statement, characterPosition),
                                    .statement = statement.text};
    }
    if (!run.error.isError()) {
        run.error = errorFromResult(result);
    }
}

void PgSession::scriptOnSync() {
    PgScriptState& run = *m_script;
    // PQtransactionStatus answers ACTIVE whenever libpq still has commands
    // queued, so it means something only at a sync with nothing behind it.
    // That holds at the first sync -- only one window is allowed out until
    // BEGIN is confirmed -- and at the end, which waits for everything.
    const PGTransactionStatusType transaction = PQtransactionStatus(m_conn.get());

    if (run.phase == PgScriptState::Phase::Ending) {
        // Whatever COMMIT or ROLLBACK said, the session must come out of it
        // with no transaction. If it did not, it is not reused: closing it is
        // the one step that is certain to end the transaction.
        scriptFinish(!run.endFailed && transaction == PQTRANS_IDLE);
        return;
    }

    switch (transaction) {
    case PQTRANS_INTRANS:
    case PQTRANS_INERROR:
        run.transactionConfirmed = true;
        if (m_state != State::Cancelling && m_state != State::DrainingAfterCancel) {
            setState(State::ReadingResults);
        }
        return;
    case PQTRANS_IDLE:
        // No transaction. If BEGIN failed, nothing ran. Otherwise something
        // ended it, and every statement after that point ran in a transaction
        // of its own, committed at its window's sync.
        run.stopSending = true;
        if (!run.beginFailed) {
            markTransactionEnded(run);
            if (!run.inFlight.empty()) {
                scriptRequestServerCancel();
            }
        }
        return;
    case PQTRANS_ACTIVE:
    case PQTRANS_UNKNOWN:
        return;
    }
}

// --- ending ----------------------------------------------------------------

void PgSession::scriptEmitProgress() {
    if (!m_script) {
        return;
    }
    PgScriptState& run = *m_script;
    if (run.sent == run.reportedSent && run.done == run.reportedDone && run.log.isEmpty() &&
        run.notices.isEmpty() && run.finished.empty()) {
        return;
    }
    ScriptProgress progress;
    progress.sent = run.sent;
    progress.done = run.done;
    progress.backendPid = m_conn ? PQbackendPID(m_conn.get()) : 0;
    progress.log = run.log.take();
    progress.notices = run.notices.take();
    progress.results.reserve(run.finished.size());
    for (ScriptResult& result : run.finished) {
        progress.results.push_back(std::move(result));
    }
    run.finished.clear();
    progress.resultsNotKept = run.finishedDropped;
    run.finishedDropped = 0;
    run.reportedSent = run.sent;
    run.reportedDone = run.done;
    emit scriptProgress(run.request.runId, std::move(progress));
}

ScriptOutcome PgSession::scriptSettledOutcome() const {
    const PgScriptState& run = *m_script;
    if (run.transactionEnded) {
        return ScriptOutcome::TransactionEnded;
    }
    if (run.endSent == Sent::Commit) {
        if (run.commitConfirmed) {
            return ScriptOutcome::Committed;
        }
        return run.endFailed ? ScriptOutcome::Failed : ScriptOutcome::CommitUnknown;
    }
    if (run.cancelRequested) {
        return ScriptOutcome::Cancelled;
    }
    if (run.error.isError() || run.endSent != Sent::Rollback) {
        // Failed, or stopped before reaching its end.
        return ScriptOutcome::Failed;
    }
    return ScriptOutcome::Checked;
}

ScriptSummary PgSession::scriptSummary(ScriptOutcome outcome) const {
    const PgScriptState& run = *m_script;
    ScriptSummary summary;
    summary.outcome = outcome;
    summary.error = run.error;
    summary.failure = run.failure;
    summary.sent = run.sent;
    summary.done = run.done;
    summary.elapsed = std::chrono::microseconds(run.timer.nsecsElapsed() / 1000);
    if (outcome == ScriptOutcome::CommitUnknown) {
        summary.error =
            core::Error(core::ErrorKind::Connection,
                        QStringLiteral("The connection was lost after COMMIT was sent. Whether "
                                       "the changes were saved cannot be known from here."))
                .withNextAction(QStringLiteral(
                    "Check the data on the server before running the script again."));
    }
    return summary;
}

void PgSession::scriptFinish(bool connectionUsable) {
    m_scriptTick.stop();
    scriptEmitProgress();
    const ScriptSummary summary = scriptSummary(scriptSettledOutcome());
    const quint64 runId = m_script->request.runId;

    // Leaving pipeline mode needs every result collected. They have been, so
    // this only fails on a libpq that disagrees -- and then the session is not
    // reused. PQgetResult is called only when it will not wait.
    if (connectionUsable) {
        int attempts = 0;
        while (PQexitPipelineMode(m_conn.get()) == 0) {
            if (++attempts > 4 || PQisBusy(m_conn.get()) != 0) {
                connectionUsable = false;
                break;
            }
            PgResultPtr leftover(PQgetResult(m_conn.get()));
        }
    }

    scriptRestoreNoticeReceiver();
    m_script.reset();
    m_job = Job::None;
    m_cancelDeadline.stop();
    disarm(m_main);
    if (connectionUsable) {
        setState(State::Idle);
    } else {
        teardown();
        setState(State::Failed);
    }
    emit scriptFinished(runId, summary);
}

void PgSession::scriptAbandon(const core::Error& error) {
    if (!m_script) {
        return;
    }
    m_scriptTick.stop();
    scriptEmitProgress();

    PgScriptState& run = *m_script;
    const ScriptOutcome outcome = scriptSettledOutcome();
    if (!run.error.isError()) {
        const bool nothingSaved =
            outcome == ScriptOutcome::Failed || outcome == ScriptOutcome::Cancelled;
        run.error = nothingSaved && error.kind() == core::ErrorKind::Connection
                        ? core::Error(error).withNextAction(QStringLiteral(
                              "Nothing was saved: the server rolls back an open transaction "
                              "when its connection drops."))
                        : error;
    }
    const ScriptSummary summary = scriptSummary(outcome);
    const quint64 runId = run.request.runId;

    scriptRestoreNoticeReceiver();
    m_script.reset();
    m_job = Job::None;
    teardown();
    setState(State::Failed);
    emit scriptFinished(runId, summary);
    if (error.kind() == core::ErrorKind::Connection) {
        emit lost(error);
    }
}

} // namespace bazashi::db::pg
