// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgSession.h"

#include <QThread>

#include <algorithm>
#include <atomic>
#include <utility>

#include "db/pg/PgBlockingWorker.h"
#include "db/pg/PgError.h"

namespace bazashi::db::pg {
namespace {

/// Work converted in one pass of the reactor before yielding to the event loop.
///
/// The point is not throughput, it is responsiveness: a queued cancel() cannot
/// be serviced while this thread is inside a conversion loop, so the loop has to
/// end and come back. A single cell larger than the byte budget is an explicit
/// exception -- the current row is always finished, or one wide value would
/// make no progress at all.
constexpr int kMaxRowsPerActivation = 2000;
constexpr std::size_t kMaxBytesPerActivation = 1U << 20U;

quint64 nextCancelId() {
    static std::atomic<quint64> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

constexpr const char* kReassertReadOnly = "SET default_transaction_read_only = on";
/// Issued on a read-only connection after *every* statement that leaves the
/// session inside a transaction.
///
/// `default_transaction_read_only = on` is only a default: `BEGIN READ WRITE`
/// overrides it, and -- measured against PostgreSQL 13 and 18 rather than
/// assumed -- so does a later `SET TRANSACTION READ WRITE`, even on a
/// transaction that was already explicitly read-only. Enforcing once when the
/// transaction opens is therefore not enough. Re-asserting after every
/// statement is the transaction-scoped twin of the session GUC rule in
/// ADR-0008, and costs the same one extra round trip.
constexpr const char* kEnforceTransactionReadOnly = "SET TRANSACTION READ ONLY";

/// libpq declares these as taking a non-const PGresult* even though neither
/// modifies it. The casts are confined here rather than sprinkled at each call.
const char* commandStatus(const PGresult* result) {
    return PQcmdStatus(const_cast<PGresult*>(result));
}

const char* commandTuples(const PGresult* result) {
    return PQcmdTuples(const_cast<PGresult*>(result));
}

constexpr const char* kShowMaxIdentifierLength = "SHOW max_identifier_length";
constexpr const char* kSetSessionReadOnly = "SET SESSION CHARACTERISTICS AS TRANSACTION READ ONLY";

} // namespace

PgSession::PgSession(QObject* parent, std::shared_ptr<ResultMemoryBudget> memoryBudget)
    : QObject(parent),
      m_memoryBudget(memoryBudget ? std::move(memoryBudget)
                                  : std::make_shared<ResultMemoryBudget>()),
      m_openDeadline(this),
      m_cancelDeadline(this) {
    // Parented to the session on purpose. A QTimer member without a parent
    // keeps the thread affinity of whoever constructed it, and moveToThread
    // moves only children -- so a session created on the GUI thread and moved
    // onto a pool thread would leave its deadline behind. Every start() from
    // the reactor then fails with "Timers cannot be started from another
    // thread", and the connect timeout simply never fires. It worked in the
    // tests that ran a session on the main thread, and only there.
    m_openDeadline.setSingleShot(true);
    connect(&m_openDeadline, &QTimer::timeout, this, &PgSession::onConnectDeadline);
    m_cancelDeadline.setSingleShot(true);
    m_cancelDeadline.setInterval(10000);
    connect(&m_cancelDeadline, &QTimer::timeout, this, [this] {
        if (m_execution && m_execution->cancelDispatchPending) {
            failExecution(
                core::Error(core::ErrorKind::Connection,
                            QStringLiteral("Cancellation did not finish. The connection was "
                                           "closed to keep a late cancel from affecting another "
                                           "statement."))
                    .withNextAction(QStringLiteral("Check the server and reconnect. Any open "
                                                   "transaction was rolled back on disconnect.")),
                m_execution->rowsDelivered > 0 ? ResultState::Partial : ResultState::Failed);
        }
    });
}

PgSession::~PgSession() {
    // Silent teardown: a destructor is not a place to emit signals that other
    // objects may act on while this one is half-destroyed.
    teardown();
}

const char* PgSession::toString(State state) noexcept {
    switch (state) {
    case State::Disconnected:
        return "disconnected";
    case State::Connecting:
        return "connecting";
    case State::Initializing:
        return "initializing";
    case State::Idle:
        return "idle";
    case State::FlushingQuery:
        return "flushing-query";
    case State::ReadingResults:
        return "reading-results";
    case State::Cancelling:
        return "cancelling";
    case State::DrainingAfterCancel:
        return "draining-after-cancel";
    case State::Failed:
        return "failed";
    case State::Closing:
        return "closing";
    }
    return "unknown";
}

bool PgSession::isOpen() const noexcept {
    return m_conn != nullptr && m_state != State::Disconnected && m_state != State::Failed &&
           m_state != State::Closing;
}

void PgSession::setState(State state) {
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged(state);
}

// --- socket channels -------------------------------------------------------

// This registers signal connections whose receiver is `this`; marking it const
// would advertise that the session is unaffected by the call, which is the
// opposite of true.
// NOLINTNEXTLINE(readability-make-member-function-const)
void PgSession::ensureChannel(Channel& channel, int fd, ChannelSlot slot) {
    if (channel.fd == fd && channel.readNotifier) {
        return;
    }

    // The descriptor genuinely changes: libpq opens a new socket when it moves
    // on to the next address of a multi-host target, and PQcancelSocket can
    // report a different descriptor between polls. Notifiers bound to the old
    // one would either never fire or fire on a reused fd belonging to something
    // else entirely.
    channel.readNotifier.reset();
    channel.writeNotifier.reset();
    channel.fd = fd;

    if (fd < 0) {
        return;
    }

    channel.readNotifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
    channel.writeNotifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Write);
    channel.readNotifier->setEnabled(false);
    channel.writeNotifier->setEnabled(false);

    connect(channel.readNotifier.get(), &QSocketNotifier::activated, this, slot);
    connect(channel.writeNotifier.get(), &QSocketNotifier::activated, this, slot);
}

void PgSession::disarm(Channel& channel) {
    // A write notifier on a writable socket fires on every pass of the event
    // loop. Disarming before doing any work is what stops the reactor from
    // spinning at 100% CPU the moment there is nothing left to send.
    if (channel.readNotifier) {
        channel.readNotifier->setEnabled(false);
    }
    if (channel.writeNotifier) {
        channel.writeNotifier->setEnabled(false);
    }
}

void PgSession::armRead(Channel& channel) {
    if (channel.readNotifier) {
        channel.readNotifier->setEnabled(true);
    }
    if (channel.writeNotifier) {
        channel.writeNotifier->setEnabled(false);
    }
}

void PgSession::armWrite(Channel& channel) {
    if (channel.writeNotifier) {
        channel.writeNotifier->setEnabled(true);
    }
    if (channel.readNotifier) {
        channel.readNotifier->setEnabled(false);
    }
}

void PgSession::armReadWrite(Channel& channel) {
    if (channel.readNotifier) {
        channel.readNotifier->setEnabled(true);
    }
    if (channel.writeNotifier) {
        channel.writeNotifier->setEnabled(true);
    }
}

void PgSession::releaseChannel(Channel& channel) {
    disarm(channel);
    channel.readNotifier.reset();
    channel.writeNotifier.reset();
    channel.fd = -1;
}

// --- opening ---------------------------------------------------------------

void PgSession::open(bazashi::db::ConnectionConfig config, const QString& password) {
    Q_ASSERT(thread() == QThread::currentThread());

    if (m_state != State::Disconnected && m_state != State::Failed) {
        emit openFailed(core::Error(core::ErrorKind::Internal,
                                    QStringLiteral("This session is already in use."))
                            .withNextAction(QStringLiteral("Close the connection first.")));
        return;
    }

    m_config = std::move(config);
    const QString validationError = m_config.validationError();
    if (!validationError.isEmpty()) {
        emit openFailed(core::Error(core::ErrorKind::Config, validationError)
                            .withNextAction(QStringLiteral("Correct the connection settings.")));
        return;
    }

    m_capabilities = Capabilities::forCompiledLibpq();
    m_parameters = ConnectionParameters::build(m_config, password);
    m_openInFlight = true;

    // Non-blocking from the very first packet: PQconnectdbParams would block
    // this thread, and every other session sharing it, for the whole TCP and
    // TLS handshake.
    m_conn.reset(PQconnectStartParams(m_parameters.keywords(), m_parameters.values(), 0));
    if (!m_conn) {
        failOpen(core::Error(core::ErrorKind::Internal,
                             QStringLiteral("Could not allocate a PostgreSQL connection.")));
        return;
    }
    if (PQstatus(m_conn.get()) == CONNECTION_BAD) {
        failOpen(
            errorFromConnection(m_conn.get(), QStringLiteral("while starting the connection")));
        return;
    }

    setState(State::Connecting);

    // libpq ignores connect_timeout when the connection is driven with
    // PQconnectPoll, so the deadline is ours to enforce. It covers setup as
    // well as the handshake: a server that accepts the socket and then never
    // answers a GUC query has not finished connecting either.
    m_openDeadline.start(static_cast<int>(m_config.connectTimeout.count()));

    ensureChannel(m_main, PQsocket(m_conn.get()), &PgSession::onMainChannelActivity);

    // The documented loop says to behave as though PQconnectPoll had last
    // returned PGRES_POLLING_WRITING, so the first thing to wait for is the
    // socket becoming writable.
    armWrite(m_main);
}

void PgSession::driveConnect() {
    disarm(m_main);
    if (!m_conn) {
        return;
    }

    const PostgresPollingStatusType status = PQconnectPoll(m_conn.get());

    // Re-read the descriptor after every poll: it changes when libpq gives up
    // on one address of a multi-host target and opens a socket to the next.
    ensureChannel(m_main, PQsocket(m_conn.get()), &PgSession::onMainChannelActivity);

    switch (status) {
    case PGRES_POLLING_READING:
        armRead(m_main);
        return;
    case PGRES_POLLING_WRITING:
        armWrite(m_main);
        return;
    case PGRES_POLLING_OK:
        beginInitialize();
        return;
    case PGRES_POLLING_FAILED:
    case PGRES_POLLING_ACTIVE:
    default:
        failOpen(errorFromConnection(m_conn.get(), QStringLiteral("while connecting")));
        return;
    }
}

void PgSession::beginInitialize() {
    setState(State::Initializing);

    if (PQsetnonblocking(m_conn.get(), 1) != 0) {
        failOpen(errorFromConnection(m_conn.get(),
                                     QStringLiteral("while switching to non-blocking mode")));
        return;
    }

    // The whole result pipeline hands raw cell bytes to QString::fromUtf8, and
    // PostgreSQL counts error positions in characters. Both assumptions break
    // silently under another encoding, so a server that ignored our request is
    // refused rather than tolerated.
    const char* encoding = PQparameterStatus(m_conn.get(), "client_encoding");
    m_capabilities.clientEncoding = encoding != nullptr ? QString::fromUtf8(encoding) : QString();
    if (m_capabilities.clientEncoding.compare(QLatin1String("UTF8"), Qt::CaseInsensitive) != 0) {
        failOpen(core::Error(core::ErrorKind::Connection,
                             QStringLiteral("The server is using client encoding \"%1\"; "
                                            "bazashi requires UTF8.")
                                 .arg(m_capabilities.clientEncoding))
                     .withNextAction(QStringLiteral(
                         "Check for a client_encoding override in the server or role settings.")));
        return;
    }

    m_capabilities.serverVersionNum = PQserverVersion(m_conn.get());
    m_capabilities.libpqVersionNum = PQlibVersion();

    m_job = Job::Setup;
    m_setupSteps.clear();
    m_setupIndex = 0;
    m_setupError = {};

    m_setupSteps.push_back(SetupStep{
        .sql = QByteArray(kShowMaxIdentifierLength), .onResult = [this](const PGresult* result) {
            if (PQntuples(result) == 1 && PQnfields(result) == 1 &&
                PQgetisnull(result, 0, 0) == 0) {
                bool ok = false;
                const int value = QString::fromUtf8(PQgetvalue(result, 0, 0)).toInt(&ok);
                if (ok && value > 0) {
                    // SHOW max_identifier_length already reports
                    // NAMEDATALEN - 1, i.e. the usable length. It is
                    // not NAMEDATALEN.
                    m_capabilities.maxIdentifierLength = value;
                }
            }
        }});

    if (m_config.readOnly) {
        // Belt and braces with the connect-time `options` parameter. Neither is
        // authoritative -- only a read-only role is -- but together they close
        // the window where a write could be issued before setup finished.
        m_setupSteps.push_back(
            SetupStep{.sql = QByteArray(kSetSessionReadOnly), .onResult = nullptr});
    }

    runNextSetupStep();
}

void PgSession::runNextSetupStep() {
    if (m_setupIndex >= m_setupSteps.size()) {
        finishInitialize();
        return;
    }
    startStatement(m_setupSteps[m_setupIndex].sql);
}

void PgSession::finishInitialize() {
    m_openDeadline.stop();
    m_setupSteps.clear();
    m_setupIndex = 0;
    m_pump = Pump::None;
    m_job = Job::None;
    m_openInFlight = false;
    m_transactionState = TransactionState::Idle;
    disarm(m_main);
    setState(State::Idle);
    emit opened(m_capabilities);
}

// --- statement pump --------------------------------------------------------

void PgSession::startStatement(const QByteArray& sql) {
    if (!m_conn) {
        return;
    }

    if (PQsendQuery(m_conn.get(), sql.constData()) == 0) {
        failOpen(errorFromConnection(m_conn.get(), QStringLiteral("while sending a statement")));
        return;
    }

    m_pump = Pump::Flushing;
    if (m_state == State::Idle) {
        setState(State::FlushingQuery);
    }
    continueFlush();
}

void PgSession::continueFlush() {
    disarm(m_main);
    if (!m_conn) {
        return;
    }

    // Consume first. libpq's documented non-blocking loop requires reading
    // whatever the server has already sent before flushing again; skipping it
    // can deadlock with both ends waiting to write.
    if (PQconsumeInput(m_conn.get()) == 0) {
        failOpen(
            errorFromConnection(m_conn.get(), QStringLiteral("while reading from the server")));
        return;
    }

    const int flushResult = PQflush(m_conn.get());
    if (flushResult < 0) {
        failOpen(errorFromConnection(m_conn.get(), QStringLiteral("while sending a statement")));
        return;
    }
    if (flushResult == 1) {
        // Output is still buffered. Either direction becoming ready is a reason
        // to try again, so both notifiers are armed.
        armReadWrite(m_main);
        return;
    }

    m_pump = Pump::Reading;
    if (m_state == State::FlushingQuery) {
        setState(State::ReadingResults);
    }
    readResults();
}

void PgSession::readResults() {
    disarm(m_main);
    m_continuationScheduled = false;
    if (!m_conn) {
        return;
    }

    // Finish whatever was left mid-conversion when the previous pass yielded.
    if (m_pendingRows) {
        convertPendingRows();
        if (m_pendingRows) {
            scheduleContinuation();
            return;
        }
    }

    if (PQconsumeInput(m_conn.get()) == 0) {
        const core::Error error =
            errorFromConnection(m_conn.get(), QStringLiteral("while reading from the server"));
        if (m_job == Job::Execute) {
            // Rows already delivered are kept: losing a connection halfway
            // through does not make the rows the user already waited for less
            // real. See docs/adr/0006.
            failExecution(error,
                          m_execution && m_execution->rowsDelivered > 0 ? ResultState::Partial
                                                                        : ResultState::Failed);
        } else {
            failOpen(error);
        }
        return;
    }

    int resultsProcessed = 0;
    while (PQisBusy(m_conn.get()) == 0) {
        if (resultsProcessed++ >= kMaxRowsPerActivation) {
            scheduleContinuation();
            return;
        }
        PgResultPtr result(PQgetResult(m_conn.get()));
        if (!result) {
            // Drained to null. This is the only path that ends a statement, so
            // the connection is always left in a reusable state.
            onStatementComplete();
            return;
        }

        const ExecStatusType status = PQresultStatus(result.get());
        if (m_job == Job::Execute && isExecutionResultStatus(status)) {
            handleTuplesResult(std::move(result));
            convertPendingRows();
            if (m_pendingRows) {
                scheduleContinuation();
                return;
            }
            continue;
        }

        onStatementResult(result.get());
    }

    armRead(m_main);
}

void PgSession::onStatementResult(const PGresult* result) {
    const ExecStatusType status = PQresultStatus(result);
    const bool executing = m_job == Job::Execute && m_execution.has_value();

    if (status == PGRES_FATAL_ERROR) {
        // Recorded rather than acted on immediately: the connection still has
        // to be drained to null before it can be used or closed cleanly. The
        // first error wins -- a later "current transaction is aborted" would
        // otherwise mask the message that explains what actually went wrong.
        if (executing) {
            Execution& execution = *m_execution;
            if (!execution.error.isError()) {
                execution.error = errorFromResult(result, &execution.request.span);
            }
        } else if (!m_setupError.isError()) {
            m_setupError = errorFromResult(result);
        }
        return;
    }

    if (executing && status == PGRES_COMMAND_OK) {
        // A statement that produced no rows: INSERT, UPDATE, DELETE, DDL. Here
        // the server's tag and row count are exact, so they are used verbatim.
        Execution& execution = *m_execution;

        const char* tag = commandStatus(result);
        if (tag != nullptr && *tag != '\0') {
            execution.commandTag = QString::fromUtf8(tag);
            ++execution.taggedResults;
            if (execution.commandName.isEmpty()) {
                execution.commandName = execution.commandTag.section(QLatin1Char(' '), 0, 0);
            }
        }

        const char* affected = commandTuples(result);
        if (affected != nullptr && *affected != '\0') {
            bool ok = false;
            const long long value = QString::fromUtf8(affected).toLongLong(&ok);
            if (ok) {
                execution.affectedRows = value;
            }
        }

        ++execution.terminalResults;
        return;
    }

    if (m_job == Job::Setup && m_setupIndex < m_setupSteps.size() &&
        (status == PGRES_TUPLES_OK || status == PGRES_COMMAND_OK)) {
        const auto& handler = m_setupSteps[m_setupIndex].onResult;
        if (handler) {
            handler(result);
        }
    }
}

void PgSession::onStatementComplete() {
    m_pump = Pump::None;
    disarm(m_main);

    if (m_job == Job::Execute) {
        if (!m_execution) {
            m_job = Job::None;
            setState(State::Idle);
            return;
        }

        // The main query may have finished before the cancel socket did.
        // Starting the next statement now would let that late cancel kill it.
        // Both channels must be finished before setup phases or queued work
        // can use this session again.
        if (m_execution->cancelDispatchPending) {
            m_execution->statementDrained = true;
            return;
        }

        switch (m_execution->phase) {
        case ExecPhase::ReassertReadOnly:
            if (m_execution->error.isError()) {
                failExecution(m_execution->error, ResultState::Failed);
                return;
            }
            beginExecutePhase(ExecPhase::UserStatement);
            return;

        case ExecPhase::UserStatement: {
            m_transactionState = readTransactionState();

            // A read-only connection re-asserts the transaction's read-only
            // mode after every statement that leaves one open, so the statement
            // *after* a `SET TRANSACTION READ WRITE` finds a read-only
            // transaction again. Skipped for a failed transaction, where the
            // server rejects everything but ROLLBACK anyway.
            if (m_config.readOnly && m_transactionState == TransactionState::Active) {
                beginExecutePhase(ExecPhase::EnforceTransactionReadOnly);
                return;
            }
            finishExecution();
            return;
        }

        case ExecPhase::EnforceTransactionReadOnly:
            m_transactionState = readTransactionState();
            if (m_execution->error.isError()) {
                // Nothing has been written -- a statement that would write
                // comes after this one -- but the user has to be told, because
                // the guarantee they asked for is the one thing this connection
                // must never drop silently.
                m_execution->error =
                    core::Error(core::ErrorKind::Server,
                                QStringLiteral("This connection is read-only, but its open "
                                               "transaction could not be kept read-only: %1")
                                    .arg(m_execution->error.message()))
                        .withNextAction(QStringLiteral(
                            "Roll the transaction back before running anything else."));
            } else {
                m_execution->error = std::move(m_execution->userStatementError);
            }
            finishExecution();
            return;

        case ExecPhase::None:
            break;
        }
        return;
    }

    if (m_job == Job::Setup) {
        if (m_setupError.isError()) {
            core::Error error = std::move(m_setupError);
            m_setupError = {};
            failOpen(std::move(error));
            return;
        }
        ++m_setupIndex;
        runNextSetupStep();
        return;
    }

    if (m_state == State::FlushingQuery || m_state == State::ReadingResults) {
        setState(State::Idle);
    }
}

// --- executing one statement -----------------------------------------------

bool PgSession::isExecutionResultStatus(int status) {
    switch (status) {
    case PGRES_TUPLES_OK:
#if BAZASHI_LIBPQ_CHUNK_MODE
    case PGRES_TUPLES_CHUNK:
#endif
    case PGRES_SINGLE_TUPLE:
        return true;
    default:
        return false;
    }
}

void PgSession::execute(bazashi::db::ExecuteRequest request) {
    Q_ASSERT(thread() == QThread::currentThread());

    if (m_state != State::Idle) {
        CommandSummary summary;
        summary.state = ResultState::Failed;
        summary.error =
            core::Error(core::ErrorKind::Internal,
                        QStringLiteral("The connection is busy with another statement."))
                .withNextAction(QStringLiteral("Wait for the running statement, or cancel it."));
        emit resultFinished(request.executionId, summary);
        return;
    }

    Execution execution;
    execution.request = std::move(request);
    execution.timer.start();
    m_execution = std::move(execution);
    m_job = Job::Execute;

    m_execution->transactionBefore = readTransactionState();

    // A read-only connection re-asserts its GUC before every statement, because
    // a bare `SET default_transaction_read_only = off` in the editor would
    // otherwise persist into everything that followed. One extra round trip is
    // the documented price. See docs/adr/0008.
    //
    // Skipped inside an open transaction: a plain SET there is undone by a
    // ROLLBACK, so it would be theatre, and the transaction's own read-only
    // mode -- fixed when it opened, and not upgradable afterwards -- is what
    // actually governs. The GUC is re-asserted again the moment the session
    // returns to idle.
    const bool inTransaction = isInTransaction(m_execution->transactionBefore);
    beginExecutePhase(m_config.readOnly && !inTransaction ? ExecPhase::ReassertReadOnly
                                                          : ExecPhase::UserStatement);
}

TransactionState PgSession::readTransactionState() const {
    if (!m_conn) {
        return TransactionState::Unknown;
    }
    switch (PQtransactionStatus(m_conn.get())) {
    case PQTRANS_IDLE:
        return TransactionState::Idle;
    case PQTRANS_INTRANS:
        return TransactionState::Active;
    case PQTRANS_INERROR:
        return TransactionState::Failed;
    case PQTRANS_ACTIVE:
        // A statement is still in flight, so the answer is not final. Callers
        // only ask between statements, where this does not occur.
    case PQTRANS_UNKNOWN:
        break;
    }
    return TransactionState::Unknown;
}

void PgSession::beginExecutePhase(ExecPhase phase) {
    if (!m_execution) {
        return;
    }
    m_execution->phase = phase;

    switch (phase) {
    case ExecPhase::ReassertReadOnly:
        startStatement(QByteArray(kReassertReadOnly));
        return;
    case ExecPhase::EnforceTransactionReadOnly:
        m_execution->userStatementError = std::move(m_execution->error);
        m_execution->error = {};
        startStatement(QByteArray(kEnforceTransactionReadOnly));
        return;
    case ExecPhase::UserStatement:
        startUserStatement();
        return;
    case ExecPhase::None:
        return;
    }
}

void PgSession::startUserStatement() {
    if (!m_conn || !m_execution) {
        return;
    }

    m_execution->sendStartedNs = m_execution->timer.nsecsElapsed();

    // The extended protocol. PostgreSQL rejects multi-statement text here,
    // which makes the statement splitter one layer of defence rather than the
    // only one: a splitter bug cannot silently execute an extra destructive
    // statement. See docs/adr/0009.
    //
    // Parameters are sent as parameters. A browsed table's filter values are
    // user input, and a value that never reaches the parser cannot change what
    // the statement does -- which is a stronger guarantee than any amount of
    // escaping. Statements the user typed carry no parameters and take the
    // same path with nParams = 0.
    const QList<std::optional<QByteArray>>& parameters = m_execution->request.parameters;
    std::vector<const char*> values;
    values.reserve(parameters.size());
    for (const std::optional<QByteArray>& parameter : parameters) {
        // A null pointer is SQL NULL; an empty QByteArray is the empty string.
        // The QByteArrays live in the request, which outlives this call.
        values.push_back(parameter.has_value() ? parameter->constData() : nullptr);
    }

    const int sent = PQsendQueryParams(m_conn.get(),
                                       m_execution->request.sql.constData(),
                                       static_cast<int>(values.size()),
                                       /*paramTypes=*/nullptr,
                                       values.empty() ? nullptr : values.data(),
                                       /*paramLengths=*/nullptr,
                                       /*paramFormats=*/nullptr,
                                       /*resultFormat=*/0);
    if (sent == 0) {
        failExecution(errorFromConnection(m_conn.get(), QStringLiteral("while sending the query")),
                      ResultState::Failed);
        return;
    }

    // Streaming, so the grid can show the first page while the rest is still
    // arriving and so cancellation stays responsive on a huge result.
#if BAZASHI_LIBPQ_CHUNK_MODE
    if (m_capabilities.chunkedRows) {
        PQsetChunkedRowsMode(m_conn.get(), m_execution->request.chunkRows);
    }
#else
    // libpq 14-16: one PGresult per row. More overhead, same behaviour.
    PQsetSingleRowMode(m_conn.get());
#endif

    m_pump = Pump::Flushing;
    setState(State::FlushingQuery);
    continueFlush();
}

void PgSession::handleTuplesResult(PgResultPtr result) {
    if (!m_execution.has_value()) {
        return;
    }
    Execution& execution = *m_execution;

    if (!execution.columnsEmitted) {
        const int columnCount = PQnfields(result.get());
        execution.columnCount = columnCount;
        execution.columns.reserve(columnCount);

        for (int column = 0; column < columnCount; ++column) {
            ColumnMeta meta;
            const char* name = PQfname(result.get(), column);
            meta.name = name != nullptr ? QString::fromUtf8(name) : QString();
            meta.typeOid = PQftype(result.get(), column);
            meta.typeModifier = PQfmod(result.get(), column);
            meta.tableOid = PQftable(result.get(), column);
            meta.columnAttNum = PQftablecol(result.get(), column);
            meta.format = PQfformat(result.get(), column);
            execution.columns.append(meta);
        }

        execution.columnsEmitted = true;
        execution.producedRows = true;
        emit resultStarted(execution.request.executionId, execution.columns);
    }

    // In chunked-rows mode the command tag arrives on each *chunk*, carrying
    // that chunk's row count, and the terminal PGRES_TUPLES_OK carries an empty
    // tag. Recording only the terminal one produced no tag at all; recording
    // the last chunk's would report the final chunk's row count as the total.
    const char* tag = commandStatus(result.get());
    if (tag != nullptr && *tag != '\0') {
        execution.commandTag = QString::fromUtf8(tag);
        ++execution.taggedResults;
        if (execution.commandName.isEmpty()) {
            execution.commandName = execution.commandTag.section(QLatin1Char(' '), 0, 0);
        }
    }

    const ExecStatusType status = PQresultStatus(result.get());
    if (status == PGRES_TUPLES_OK) {
        // A logical result ended. Counted here rather than by counting
        // PGresult objects, which chunked mode produces many of per statement.
        ++execution.terminalResults;
        if (PQntuples(result.get()) == 0) {
            return;
        }
    }

    if (!execution.resultLimitReached) {
        m_pendingRows = std::move(result);
        m_pendingRow = 0;
    }
}

void PgSession::convertPendingRows() {
    if (!m_pendingRows || !m_execution || m_execution->resultLimitReached) {
        m_pendingRows.reset();
        return;
    }

    PGresult* result = m_pendingRows.get();
    const int totalRows = PQntuples(result);
    const int columnCount = PQnfields(result);
    const ResultLimits limits = m_execution->request.resultLimits;
    const std::size_t cellBytes = static_cast<std::size_t>(columnCount) * sizeof(Cell);
    int rows = 0;
    std::size_t payloadBytes = 0;
    std::size_t storageBytes = sizeof(ResultChunk);
    QString limitReason;

    // Inspect lengths before allocating or copying. A wide value must never
    // be copied first and only then found to exceed the result budget.
    while (m_pendingRow + rows < totalRows && rows < kMaxRowsPerActivation) {
        if (limits.maxRows != 0 &&
            m_execution->rowsDelivered + static_cast<quint64>(rows) >= limits.maxRows) {
            limitReason = QStringLiteral("Result row limit reached (%1 rows).")
                              .arg(static_cast<qulonglong>(limits.maxRows));
            break;
        }
        std::size_t rowPayload = 0;
        for (int column = 0; column < columnCount; ++column) {
            rowPayload += static_cast<std::size_t>(
                std::max(0, PQgetlength(result, m_pendingRow + rows, column)));
        }
        const std::size_t nextStorage = storageBytes + cellBytes + rowPayload;
        if (nextStorage > m_memoryBudget->limitBytes() ||
            (limits.maxBytes != 0 &&
             (m_execution->bytesDelivered > limits.maxBytes ||
              nextStorage > limits.maxBytes - m_execution->bytesDelivered))) {
            limitReason = QStringLiteral("Result memory limit reached.");
            break;
        }
        storageBytes = nextStorage;
        payloadBytes += rowPayload;
        ++rows;
        // One wide row may exceed the activation budget, but only after
        // passing both the result and shared live-memory limits above.
        if (payloadBytes >= kMaxBytesPerActivation) {
            break;
        }
    }

    if (rows > 0) {
        auto reservation = ResultMemoryReservation::acquire(m_memoryBudget, storageBytes);
        if (!reservation) {
            stopForResultLimit(QStringLiteral("Memory limit for open results reached."));
            return;
        }
        auto chunk = std::make_shared<ResultChunk>(columnCount, std::move(*reservation));
        chunk->reserve(rows, payloadBytes);
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columnCount; ++column) {
                if (PQgetisnull(result, m_pendingRow, column) != 0) {
                    chunk->appendNull();
                } else {
                    chunk->appendValue(PQgetvalue(result, m_pendingRow, column),
                                       PQgetlength(result, m_pendingRow, column),
                                       PQfformat(result, column) == 1);
                }
            }
            ++m_pendingRow;
        }
        m_execution->rowsDelivered += static_cast<quint64>(rows);
        m_execution->bytesDelivered += storageBytes;
        emit rowsChunk(m_execution->request.executionId, ResultChunkPtr(std::move(chunk)));
    }

    if (!limitReason.isEmpty()) {
        stopForResultLimit(limitReason);
    } else if (m_pendingRow >= totalRows) {
        m_pendingRows.reset();
        m_pendingRow = 0;
    }
}

void PgSession::stopForResultLimit(const QString& reason) {
    if (!m_execution || m_execution->resultLimitReached) {
        return;
    }
    m_execution->resultLimitReached = true;
    m_execution->error =
        core::Error(core::ErrorKind::ResourceLimit, reason)
            .withNextAction(QStringLiteral("Close result tabs to free memory, or add a LIMIT or "
                                           "filter and run again. Use a whole-table export to "
                                           "write a large table without retaining all its rows."));
    m_pendingRows.reset();
    m_pendingRow = 0;
    // Keep pumping and discard further rows until PQgetResult returns null.
    // The limit is not a claim that a write was rolled back: transaction state
    // is still reported from the server, including when cancellation races it.
    cancel(m_execution->request.executionId);
}

void PgSession::scheduleContinuation() {
    if (m_continuationScheduled) {
        return;
    }
    m_continuationScheduled = true;
    // A zero timer rather than a direct call: returning to the event loop is
    // the entire point, because that is when a queued cancel() gets serviced.
    QTimer::singleShot(0, this, &PgSession::readResults);
}

void PgSession::finishExecution() {
    if (!m_execution) {
        m_job = Job::None;
        setState(State::Idle);
        return;
    }

    CommandSummary summary;
    // A tag is only exact when exactly one result carried it. With several --
    // which is what chunked mode produces for a row-returning statement -- the
    // tag's count describes the last chunk, so the total is rebuilt from the
    // rows actually delivered.
    summary.commandTag =
        m_execution->taggedResults == 1
            ? m_execution->commandTag
            : QStringLiteral("%1 %2").arg(m_execution->commandName).arg(m_execution->rowsDelivered);
    if (m_execution->commandName.isEmpty()) {
        summary.commandTag.clear();
    }
    summary.rowsDelivered = m_execution->rowsDelivered;
    summary.producedRows = m_execution->producedRows;
    summary.multipleResults = m_execution->terminalResults > 1;
    summary.affectedRows = m_execution->affectedRows;
    summary.error = m_execution->error;

    if (m_execution->error.isError()) {
        summary.state = m_execution->error.kind() == core::ErrorKind::Cancelled
                            ? ResultState::Cancelled
                            : ResultState::Failed;
        // Rows that already arrived are kept and reported, whatever went wrong
        // afterwards.
        if (m_execution->rowsDelivered > 0 && summary.state == ResultState::Failed) {
            summary.state = ResultState::Partial;
        }
    }

    summary.transactionState = m_transactionState;

    const qint64 totalNs = m_execution->timer.nsecsElapsed();
    summary.queueWait = m_execution->request.queueWait;
    summary.execution = std::chrono::microseconds((totalNs - m_execution->sendStartedNs) / 1000);
    summary.totalElapsed = std::chrono::microseconds(totalNs / 1000) + summary.queueWait;

    const quint64 executionId = m_execution->request.executionId;
    m_execution.reset();
    m_job = Job::None;
    m_pendingRows.reset();
    m_pendingRow = 0;
    setState(State::Idle);

    emit resultFinished(executionId, summary);
}

void PgSession::failExecution(core::Error error, ResultState state) {
    if (!m_execution) {
        return;
    }
    m_execution->error = std::move(error);

    // A connection-level failure means the session is unusable; a server error
    // does not. Only the former tears anything down.
    const bool connectionLost = m_execution->error.kind() == core::ErrorKind::Connection;

    CommandSummary summary;
    summary.state = state;
    summary.error = m_execution->error;
    summary.commandTag = m_execution->commandTag;
    summary.rowsDelivered = m_execution->rowsDelivered;
    summary.producedRows = m_execution->producedRows;
    summary.queueWait = m_execution->request.queueWait;

    const qint64 totalNs = m_execution->timer.nsecsElapsed();
    summary.execution = std::chrono::microseconds((totalNs - m_execution->sendStartedNs) / 1000);
    summary.totalElapsed = std::chrono::microseconds(totalNs / 1000) + summary.queueWait;

    const quint64 executionId = m_execution->request.executionId;
    m_execution.reset();
    m_job = Job::None;
    m_pendingRows.reset();
    m_pendingRow = 0;
    m_pump = Pump::None;

    if (connectionLost) {
        teardown();
        setState(State::Failed);
    } else {
        setState(State::Idle);
    }

    emit resultFinished(executionId, summary);
    if (connectionLost) {
        // After the result, not instead of it: the statement still has an
        // outcome the tab is waiting for, and announcing the loss first would
        // have the connection tear itself down mid-delivery.
        emit lost(summary.error);
    }
}

// --- cancellation ----------------------------------------------------------

void PgSession::cancel(quint64 executionId) {
    Q_ASSERT(thread() == QThread::currentThread());

    // Everything below is a deliberate no-op rather than an error. Cancelling
    // something that already finished, or cancelling twice because the user hit
    // Escape twice, is normal behaviour and must not disturb anything.
    if (!m_execution.has_value() || m_execution->request.executionId != executionId) {
        return;
    }
    if (m_execution->cancelRequested) {
        return;
    }
    if (m_state != State::FlushingQuery && m_state != State::ReadingResults) {
        return;
    }

    m_execution->cancelRequested = true;
    m_execution->cancelDispatchPending = true;
    m_cancelDeadline.start();
    setState(State::Cancelling);
    dispatchCancel();
}

void PgSession::dispatchCancel() {
    if (!m_conn || !m_execution.has_value()) {
        return;
    }

    const quint64 executionId = m_execution->request.executionId;

#if BAZASHI_LIBPQ_ASYNC_CANCEL && !BAZASHI_FORCE_LEGACY_CANCEL
    // libpq 17+: the cancel request is itself a non-blocking connection, with
    // its own socket, polled exactly like the main one.
    m_cancelConn.reset(PQcancelCreate(m_conn.get()));
    if (!m_cancelConn) {
        onCancelDispatched(false, QStringLiteral("Could not create a cancel connection."));
        return;
    }

    if (PQcancelStart(m_cancelConn.get()) == 0) {
        const char* message = PQcancelErrorMessage(m_cancelConn.get());
        onCancelDispatched(false,
                           message != nullptr ? QString::fromUtf8(message).trimmed() : QString());
        return;
    }

    ensureChannel(
        m_cancel, PQcancelSocket(m_cancelConn.get()), &PgSession::onCancelChannelActivity);
    // Same convention as PQconnectPoll: behave as though the last poll returned
    // PGRES_POLLING_WRITING.
    armWrite(m_cancel);
#else
    // libpq 14-16: PQcancel blocks, so it runs on the shared blocking worker.
    // Never on this thread -- other sessions live here.
    PgCancelPtr token(PQgetCancel(m_conn.get()));

    PgBlockingWorker& worker = PgBlockingWorker::shared();
    const quint64 cancelId = nextCancelId();
    m_legacyCancelConnection =
        connect(&worker,
                &PgBlockingWorker::cancelDispatched,
                this,
                [this, executionId, cancelId](quint64 id, bool delivered, const QString& message) {
                    if (id == cancelId) {
                        disconnect(m_legacyCancelConnection);
                        if (!m_execution || m_execution->request.executionId != executionId ||
                            !m_execution->cancelDispatchPending) {
                            return;
                        }
                        onCancelDispatched(delivered, message);
                    }
                });

    worker.requestCancel(cancelId, std::move(token));
#endif
    Q_UNUSED(executionId);
}

void PgSession::onCancelChannelActivity() {
    driveCancelPoll();
}

void PgSession::driveCancelPoll() {
#if BAZASHI_LIBPQ_ASYNC_CANCEL && !BAZASHI_FORCE_LEGACY_CANCEL
    disarm(m_cancel);
    if (!m_cancelConn) {
        return;
    }

    const PostgresPollingStatusType status = PQcancelPoll(m_cancelConn.get());

    // Re-read the descriptor after every poll; PQcancelSocket can report a
    // different one as the request progresses.
    ensureChannel(
        m_cancel, PQcancelSocket(m_cancelConn.get()), &PgSession::onCancelChannelActivity);

    switch (status) {
    case PGRES_POLLING_READING:
        armRead(m_cancel);
        return;
    case PGRES_POLLING_WRITING:
        armWrite(m_cancel);
        return;
    case PGRES_POLLING_OK:
        onCancelDispatched(true, QString());
        return;
    case PGRES_POLLING_FAILED:
    case PGRES_POLLING_ACTIVE:
    default: {
        const char* message = PQcancelErrorMessage(m_cancelConn.get());
        onCancelDispatched(false,
                           message != nullptr ? QString::fromUtf8(message).trimmed() : QString());
        return;
    }
    }
#endif
}

void PgSession::onCancelDispatched(bool delivered, const QString& errorMessage) {
    m_cancelDeadline.stop();
    releaseCancelConnection();

    if (m_execution.has_value() && !delivered) {
        m_execution->cancelDispatchFailed = true;
        m_execution->cancelDispatchError = errorMessage;
    }

    // Delivered is not cancelled. The server may have finished the query before
    // the request arrived, or may ignore it entirely. The main connection still
    // has to produce a terminal result, and only SQLSTATE 57014 proves anything.
    if (m_state == State::Cancelling) {
        setState(State::DrainingAfterCancel);
    }
    if (m_execution) {
        m_execution->cancelDispatchPending = false;
        if (m_execution->statementDrained) {
            m_execution->statementDrained = false;
            onStatementComplete();
        }
    }
}

void PgSession::releaseCancelConnection() {
    m_cancelDeadline.stop();
    disconnect(m_legacyCancelConnection);
    releaseChannel(m_cancel);
#if BAZASHI_LIBPQ_ASYNC_CANCEL
    m_cancelConn.reset();
#endif
}

// --- failure and teardown --------------------------------------------------

void PgSession::onConnectDeadline() {
    if (m_state != State::Connecting && m_state != State::Initializing) {
        return;
    }
    const double seconds = static_cast<double>(m_config.connectTimeout.count()) / 1000.0;
    const QString message = QStringLiteral("Connecting to %1 timed out after %2 s.")
                                .arg(m_config.displayTarget())
                                .arg(seconds, 0, 'g', 3);

    // Our own deadline, but the same failure a user experiences as "it just sat
    // there", so it gets the same advice as libpq's own timeout rather than a
    // second opinion written in a different voice. The message keeps how long
    // we waited, which the shared text cannot know.
    ConnectTarget target;
    target.host = m_config.host;
    target.port = m_config.port;
    target.user = m_config.user;
    target.database = m_config.database;

    failOpen(core::Error(core::ErrorKind::Connection, message)
                 .withNextAction(diagnoseConnectFailure(message, target).nextAction));
}

void PgSession::failOpen(core::Error error) {
    const bool wasOpening = m_openInFlight;
    m_openInFlight = false;
    teardown();
    setState(State::Failed);

    if (wasOpening) {
        emit openFailed(std::move(error));
    }
}

void PgSession::teardown() {
    m_openDeadline.stop();
    releaseChannel(m_main);
    releaseCancelConnection();
    m_pump = Pump::None;
    m_setupSteps.clear();
    m_setupIndex = 0;
    m_pendingRows.reset();
    m_pendingRow = 0;
    m_continuationScheduled = false;
    m_conn.reset();
}

void PgSession::close() {
    Q_ASSERT(thread() == QThread::currentThread());

    if (m_state == State::Disconnected) {
        return;
    }

    // Closing mid-connect is a supported path, not an edge case: it is what
    // happens when the user quits while a slow server is still handshaking.
    setState(State::Closing);
    m_openInFlight = false;
    // The server rolls an open transaction back when the connection drops, so
    // the session's answer after this is "no transaction", not the stale one.
    m_transactionState = TransactionState::Unknown;

    // Ask the server to stop before dropping the socket.
    //
    // PQfinish alone is not enough: PostgreSQL only notices a disconnected
    // client the next time the backend tries to write, so a `SELECT
    // pg_sleep(30)` keeps a backend busy for the full thirty seconds after the
    // user has quit. A PGcancel token is a self-contained snapshot -- it stays
    // valid after PQfinish -- so it can be handed to the blocking worker and
    // forgotten about. Best effort by design: we are shutting down and there is
    // nothing left to poll an asynchronous cancel with.
    if (m_execution.has_value() && m_conn && (m_state == State::Closing || m_pump != Pump::None)) {
        PgCancelPtr token(PQgetCancel(m_conn.get()));
        if (token) {
            PgBlockingWorker::shared().requestCancel(nextCancelId(), std::move(token));
        }
    }

    // A caller waiting on resultFinished must not be left waiting forever
    // because someone else closed the connection underneath them.
    if (m_execution) {
        CommandSummary summary;
        summary.state = ResultState::Failed;
        summary.rowsDelivered = m_execution->rowsDelivered;
        summary.producedRows = m_execution->producedRows;
        summary.error =
            core::Error(core::ErrorKind::Connection, QStringLiteral("The connection was closed."))
                .withNextAction(QStringLiteral("Reconnect and run the query again."));
        const quint64 executionId = m_execution->request.executionId;
        m_execution.reset();
        m_job = Job::None;
        emit resultFinished(executionId, summary);
    }
    teardown();
    setState(State::Disconnected);
    emit closed();
}

void PgSession::onMainChannelActivity() {
    if (!m_conn) {
        disarm(m_main);
        return;
    }

    if (m_state == State::Connecting) {
        driveConnect();
        return;
    }

    switch (m_pump) {
    case Pump::Flushing:
        continueFlush();
        return;
    case Pump::Reading:
        readResults();
        return;
    case Pump::None:
        // Nothing is in flight; an armed notifier here would spin.
        disarm(m_main);
        return;
    }
}

} // namespace bazashi::db::pg
