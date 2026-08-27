// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgSession.h"

#include <QThread>

#include <utility>

#include "db/pg/PgError.h"

namespace bazashi::db::pg {
namespace {

constexpr const char* kShowMaxIdentifierLength = "SHOW max_identifier_length";
constexpr const char* kSetSessionReadOnly = "SET SESSION CHARACTERISTICS AS TRANSACTION READ ONLY";

} // namespace

PgSession::PgSession(QObject* parent)
    : QObject(parent) {
    m_openDeadline.setSingleShot(true);
    connect(&m_openDeadline, &QTimer::timeout, this, &PgSession::onConnectDeadline);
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
void PgSession::ensureChannel(Channel& channel, int fd) {
    if (channel.fd == fd && channel.readNotifier) {
        return;
    }

    // The descriptor genuinely changes during connection setup -- libpq opens a
    // new socket when it moves on to the next address of a multi-host target,
    // and the cancel connection has its own socket entirely. Notifiers bound to
    // the old descriptor would either never fire or fire on a reused fd
    // belonging to something else.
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

    connect(channel.readNotifier.get(),
            &QSocketNotifier::activated,
            this,
            &PgSession::onMainChannelActivity);
    connect(channel.writeNotifier.get(),
            &QSocketNotifier::activated,
            this,
            &PgSession::onMainChannelActivity);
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

    ensureChannel(m_main, PQsocket(m_conn.get()));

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
    ensureChannel(m_main, PQsocket(m_conn.get()));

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
    m_openInFlight = false;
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
    if (!m_conn) {
        return;
    }

    if (PQconsumeInput(m_conn.get()) == 0) {
        failOpen(
            errorFromConnection(m_conn.get(), QStringLiteral("while reading from the server")));
        return;
    }

    while (PQisBusy(m_conn.get()) == 0) {
        const PgResultPtr result(PQgetResult(m_conn.get()));
        if (!result) {
            // Drained to null. This is the only path that ends a statement, so
            // the connection is always left in a reusable state.
            onStatementComplete();
            return;
        }
        onStatementResult(result.get());
    }

    armRead(m_main);
}

void PgSession::onStatementResult(const PGresult* result) {
    const ExecStatusType status = PQresultStatus(result);

    if (status == PGRES_FATAL_ERROR) {
        // Recorded rather than acted on immediately: the connection still has
        // to be drained to null before it can be used or closed cleanly.
        m_setupError = errorFromResult(result);
        return;
    }

    if (m_state == State::Initializing && m_setupIndex < m_setupSteps.size() &&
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

    if (m_state == State::Initializing) {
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

// --- failure and teardown --------------------------------------------------

void PgSession::onConnectDeadline() {
    if (m_state != State::Connecting && m_state != State::Initializing) {
        return;
    }
    const double seconds = static_cast<double>(m_config.connectTimeout.count()) / 1000.0;
    failOpen(core::Error(core::ErrorKind::Connection,
                         QStringLiteral("Connecting to %1 timed out after %2 s.")
                             .arg(m_config.displayTarget())
                             .arg(seconds, 0, 'g', 3))
                 .withNextAction(QStringLiteral(
                     "Check that the server is reachable, or raise the connect timeout. "
                     "A server behind a firewall usually needs an SSH tunnel.")));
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
    m_pump = Pump::None;
    m_setupSteps.clear();
    m_setupIndex = 0;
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
