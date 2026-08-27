// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QSocketNotifier>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "core/Error.h"
#include "db/api/Capabilities.h"
#include "db/api/ConnectionConfig.h"
#include "db/pg/PgRaii.h"

namespace bazashi::db::pg {

/// One PostgreSQL connection, driven entirely by socket readiness.
///
/// A PgSession lives on a database I/O thread and is the *only* thing that ever
/// touches its PGconn -- libpq forbids concurrent manipulation of a connection,
/// and sessions share threads, so the rule is enforced by never handing the
/// pointer out rather than by documenting it.
///
/// Nothing in here blocks. Not PQconnectdbParams (PQconnectStartParams and
/// PQconnectPoll instead), not PQexec, not PQsocketPoll. A blocking call would
/// not stall one connection, it would stall every connection assigned to the
/// same thread, turning an implementation detail into a freeze in unrelated
/// tabs. See docs/adr/0007.
class PgSession : public QObject {
    Q_OBJECT

public:
    enum class State : std::uint8_t {
        Disconnected,
        Connecting,
        Initializing,
        Idle,
        FlushingQuery,
        ReadingResults,
        Cancelling,
        DrainingAfterCancel,
        Failed,
        Closing,
    };
    Q_ENUM(State)

    explicit PgSession(QObject* parent = nullptr);
    ~PgSession() override;

    PgSession(const PgSession&) = delete;
    PgSession& operator=(const PgSession&) = delete;

    [[nodiscard]] State state() const noexcept { return m_state; }
    [[nodiscard]] const Capabilities& capabilities() const noexcept { return m_capabilities; }
    [[nodiscard]] bool isOpen() const noexcept;

    [[nodiscard]] static const char* toString(State state) noexcept;

public slots:
    /// Begins connecting. The password is used only to build the libpq
    /// parameter arrays and is not retained; the caller's own copy is the
    /// caller's responsibility, since QString is implicitly shared and cannot
    /// be wiped from here.
    void open(bazashi::db::ConnectionConfig config, const QString& password);

    /// Tears the connection down from any state, including mid-connect. This is
    /// what makes quitting while connecting safe.
    void close();

signals:
    void opened(bazashi::db::Capabilities capabilities);
    void openFailed(bazashi::core::Error error);
    void closed();
    void stateChanged(bazashi::db::pg::PgSession::State state);

private:
    /// Which half of the statement pump a socket wake-up belongs to. Kept
    /// separate from State so that connection setup can run statements without
    /// the public state flapping through FlushingQuery on every GUC it applies.
    enum class Pump : std::uint8_t { None, Flushing, Reading };

    /// A socket plus its two notifiers. There is one of these per socket rather
    /// than one per session, because a cancel request has a socket of its own
    /// that must be polled while the main query socket keeps being serviced.
    struct Channel {
        int fd = -1;
        std::unique_ptr<QSocketNotifier> readNotifier;
        std::unique_ptr<QSocketNotifier> writeNotifier;
    };

    /// A statement run during connection setup, with an optional handler for
    /// its result.
    struct SetupStep {
        QByteArray sql;
        std::function<void(const PGresult*)> onResult;
    };

    void setState(State state);

    void ensureChannel(Channel& channel, int fd);
    static void disarm(Channel& channel);
    static void armRead(Channel& channel);
    static void armWrite(Channel& channel);
    static void armReadWrite(Channel& channel);
    static void releaseChannel(Channel& channel);

    void onMainChannelActivity();

    void driveConnect();
    void beginInitialize();
    void runNextSetupStep();
    void finishInitialize();

    void startStatement(const QByteArray& sql);
    void continueFlush();
    void readResults();
    void onStatementResult(const PGresult* result);
    void onStatementComplete();

    void onConnectDeadline();
    void failOpen(core::Error error);
    void teardown();

    PgConnPtr m_conn;
    ConnectionParameters m_parameters;
    ConnectionConfig m_config;
    Capabilities m_capabilities;

    State m_state = State::Disconnected;
    Pump m_pump = Pump::None;

    Channel m_main;
    QTimer m_openDeadline;

    /// True from the moment open() starts until opened() or openFailed() has
    /// been emitted. Inferring "an open is in flight" from the state machine
    /// looked equivalent and was not: libpq reports some failures -- an
    /// unresolvable host is the usual one -- synchronously from
    /// PQconnectStartParams, before the state has moved to Connecting, and the
    /// error was silently swallowed.
    bool m_openInFlight = false;

    std::vector<SetupStep> m_setupSteps;
    std::size_t m_setupIndex = 0;
    core::Error m_setupError;
};

} // namespace bazashi::db::pg

Q_DECLARE_METATYPE(bazashi::db::pg::PgSession::State)
