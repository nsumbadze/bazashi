// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QSocketNotifier>
#include <QTimer>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "core/Error.h"
#include "db/api/Capabilities.h"
#include "db/api/ConnectionConfig.h"
#include "db/api/QueryEvents.h"
#include "db/api/ResultChunk.h"
#include "db/api/ScriptRun.h"
#include "db/pg/PgRaii.h"

namespace bazashi::db::pg {

struct PgScriptState;

/// One COPY FROM STDIN in flight on a PgSession.
///
/// At namespace scope, not nested in PgSession: a nested struct with default
/// member initializers is not default-constructible to clang until the
/// enclosing class is complete, so std::optional<>::emplace() fails to compile
/// on clang 17 while GCC accepts it.
struct PgCopyState {
    enum class Phase : std::uint8_t {
        /// The COPY statement is on its way; the server has not yet said
        /// it is ready for data.
        Starting,
        Sending,
        /// The end of the data has been sent; waiting for the outcome.
        Reading,
    };
    quint64 id = 0;
    QElapsedTimer timer;
    std::deque<QByteArray> queued;
    QByteArray failure;
    core::Error error;
    QString commandTag;
    long long affectedRows = -1;
    Phase phase = Phase::Starting;
    bool inputEnded = false;
    bool dataRequested = false;
};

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

    explicit PgSession(QObject* parent = nullptr,
                       std::shared_ptr<ResultMemoryBudget> memoryBudget = {});
    ~PgSession() override;

    PgSession(const PgSession&) = delete;
    PgSession& operator=(const PgSession&) = delete;

    [[nodiscard]] State state() const noexcept { return m_state; }
    [[nodiscard]] const Capabilities& capabilities() const noexcept { return m_capabilities; }
    [[nodiscard]] bool isOpen() const noexcept;

    [[nodiscard]] static const char* toString(State state) noexcept;

    /// Pins the session's search_path to pg_catalog, before anything else runs
    /// on it. For the session that reads the catalogs: a function in somebody
    /// else's schema that happens to be called `quote_ident` must not be able
    /// to answer in the server's place, with this user's privileges.
    ///
    /// Call before open(). Never for a session running the user's own SQL,
    /// which has every right to the search_path its role was given.
    void restrictToCatalog() noexcept { m_catalogOnly = true; }

public slots:
    /// Begins connecting. The password is used only to build the libpq
    /// parameter arrays and is not retained; the caller's own copy is the
    /// caller's responsibility, since QString is implicitly shared and cannot
    /// be wiped from here.
    void open(bazashi::db::ConnectionConfig config, const QString& password);

    /// Tears the connection down from any state, including mid-connect. This is
    /// what makes quitting while connecting safe.
    void close();

    /// Runs exactly one statement. Rejected unless the session is idle;
    /// queueing is the connection layer's job, not the session's.
    void execute(bazashi::db::ExecuteRequest request);

    /// Asks the server to cancel the identified execution.
    ///
    /// Takes an id, not "the current query": a cancel that arrives just as one
    /// statement finishes must not be able to kill the *next* one. A mismatched
    /// or stale id is ignored, which also makes cancel-after-completion and
    /// repeated cancel harmless by construction.
    ///
    /// Returning from this does not mean the query stopped. It means the
    /// request was sent. The proof is SQLSTATE 57014 arriving on the main
    /// connection, and the session is not idle until it does.
    void cancel(quint64 executionId);

    /// Starts running a script: BEGIN, then statements as appendScriptStatements
    /// delivers them, through a libpq pipeline, then COMMIT or ROLLBACK. Rejected
    /// unless the session is idle. See docs/adr/0014.
    ///
    /// Input is pulled, not pushed: the session emits scriptWantsInput when its
    /// queue runs low, and the reader answers each one with a batch or with
    /// endScriptInput. That is what keeps a 50 MB file from being read into
    /// memory ahead of the network.
    void runScript(bazashi::db::ScriptRunRequest request);
    void appendScriptStatements(quint64 runId, bazashi::db::ScriptStatements statements);
    void endScriptInput(quint64 runId);
    /// Stops the run and rolls it back. Ignored once COMMIT has been sent: a
    /// cancel racing a commit could only make its outcome harder to know.
    void cancelScript(quint64 runId);

    /// Starts `COPY … FROM STDIN`. Rejected unless the session is idle. The
    /// caller owns the transaction around it: an import sends BEGIN first and
    /// COMMIT only after copyFinished reports the rows it expected.
    ///
    /// Data is pulled like a script's statements: copyWantsData asks for the
    /// next block once the previous one has gone to the socket, so a large
    /// file costs one block of memory however fast it is read.
    void runCopy(quint64 copyId, const QByteArray& sql);
    void appendCopyData(quint64 copyId, QByteArray data);
    /// Ends the data. A non-empty `failure` aborts the COPY with that reason
    /// instead: the server discards every row it was sent.
    void endCopyInput(quint64 copyId, const QString& failure);

signals:
    void opened(bazashi::db::Capabilities capabilities);

    /// Column metadata, once per result, before any rows. Emitted even when the
    /// result has no rows -- which is why it is not carried on the first chunk.
    void resultStarted(quint64 executionId, QList<bazashi::db::ColumnMeta> columns);

    /// A sealed, immutable block of rows. One pointer crosses the thread
    /// boundary; the payload is never copied again.
    void rowsChunk(quint64 executionId, bazashi::db::ResultChunkPtr chunk);

    void resultFinished(quint64 executionId, bazashi::db::CommandSummary summary);

    void openFailed(bazashi::core::Error error);
    void closed();

    /// The link went away while the session was up.
    ///
    /// Distinct from closed(), which is this application shutting the session
    /// down, and from openFailed(), which is never having got one. A session
    /// that has been torn down still *looks* usable to anything holding a
    /// pointer to it, so the loss has to be announced rather than discovered
    /// by the next statement.
    void lost(bazashi::core::Error error);
    void stateChanged(bazashi::db::pg::PgSession::State state);

    /// The run's queue is low: send one batch, or endScriptInput.
    void scriptWantsInput(quint64 runId);
    /// At most ten a second, and once more just before scriptFinished.
    void scriptProgress(quint64 runId, bazashi::db::ScriptProgress progress);
    /// Exactly once per runScript, including one that was refused.
    void scriptFinished(quint64 runId, bazashi::db::ScriptSummary summary);

    /// The previous block has been handed to the socket: send the next one,
    /// or endCopyInput.
    void copyWantsData(quint64 copyId);
    /// Exactly once per runCopy. `affectedRows` is the server's own count.
    void copyFinished(quint64 copyId, bazashi::db::CommandSummary summary);

private:
    /// What the statement pump is currently working for. Setup statements and
    /// user statements share the pump but end differently, and inferring which
    /// from the public State would tangle the two.
    enum class Job : std::uint8_t { None, Setup, Execute, Script, Copy };

    /// The steps one execute() goes through. A read-only session outside a
    /// transaction re-asserts its GUC and runs the statement inside a read-only
    /// transaction of our own; inside one of the user's, it makes sure that
    /// one still is read-only afterwards. Each is a statement, so they are
    /// phases rather than special cases inside the pump.
    enum class ExecPhase : std::uint8_t {
        None,
        ReassertReadOnly,
        /// BEGIN READ ONLY. With a transaction open around it, a COMMIT inside
        /// a DO block or a procedure is an error rather than a way out into a
        /// transaction the block can make writable.
        OpenReadOnly,
        UserStatement,
        /// Ends what OpenReadOnly began -- unless the user's statement was the
        /// one that began a transaction, which is then theirs to end.
        CloseReadOnly,
        /// Only on a read-only connection, after any statement that leaves a
        /// transaction open: re-asserts that the transaction is read-only.
        EnforceTransactionReadOnly,
    };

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

    /// Everything accumulated while one execute() is in flight.
    struct Execution {
        ExecuteRequest request;
        QElapsedTimer timer;
        qint64 sendStartedNs = 0;
        ExecPhase phase = ExecPhase::None;

        bool columnsEmitted = false;
        QList<ColumnMeta> columns;
        int columnCount = 0;

        /// The server's tag, verbatim, from the last result that carried one.
        QString commandTag;
        /// The command word from the first tag seen ("SELECT", "INSERT", ...).
        QString commandName;
        /// How many results carried a tag. In chunked mode *every chunk* does,
        /// and each reports only its own row count -- so a tag is only exact
        /// when exactly one result carried it.
        int taggedResults = 0;
        long long affectedRows = -1;
        quint64 rowsDelivered = 0;
        std::size_t bytesDelivered = 0;
        bool resultLimitReached = false;
        bool producedRows = false;
        int terminalResults = 0;
        /// The session's transaction state before this execution, which is
        /// what decides whether the read-only session GUC is worth re-asserting
        /// (it is not, inside a transaction that would roll the SET back).
        TransactionState transactionBefore = TransactionState::Unknown;
        /// OpenReadOnly ran, so there is a transaction of ours to end.
        bool wrapped = false;
        int closeAttempts = 0;
        bool cancelRequested = false;
        bool cancelDispatchPending = false;
        bool statementDrained = false;
        /// The request could not be delivered. The query then runs to
        /// completion, and saying so is more useful than pretending otherwise.
        bool cancelDispatchFailed = false;
        QString cancelDispatchError;

        core::Error error;
        core::Error userStatementError;
    };

    void setState(State state);

    using ChannelSlot = void (PgSession::*)();
    void ensureChannel(Channel& channel, int fd, ChannelSlot slot);
    static void disarm(Channel& channel);
    static void armRead(Channel& channel);
    static void armWrite(Channel& channel);
    static void armReadWrite(Channel& channel);
    static void releaseChannel(Channel& channel);

    void onMainChannelActivity();
    void onCancelChannelActivity();

    void dispatchCancel();
    void driveCancelPoll();
    void onCancelDispatched(bool delivered, const QString& errorMessage);
    void releaseCancelConnection();

    void driveConnect();
    void beginInitialize();
    void runNextSetupStep();
    void finishInitialize();

    void startStatement(const QByteArray& sql);
    void startUserStatement();
    void beginExecutePhase(ExecPhase phase);
    void onExecutePhaseComplete(Execution& execution);
    void onUserStatementComplete(Execution& execution);
    void onCloseReadOnlyComplete(Execution& execution);
    /// The pump could not send or read. Ends whatever was running: an
    /// execution still owes its caller a result.
    void failPump(core::Error error);
    /// PQtransactionStatus(), translated. Reads the server's view rather than
    /// guessing from the SQL that was sent.
    [[nodiscard]] TransactionState readTransactionState() const;
    void finishExecution();
    void failExecution(core::Error error, ResultState state);
    void handleTuplesResult(PgResultPtr result);
    void convertPendingRows();
    void stopForResultLimit(const QString& reason);
    void scheduleContinuation();
    [[nodiscard]] static bool isExecutionResultStatus(int status);
    void continueFlush();
    void readResults();
    void onStatementResult(const PGresult* result);
    void onStatementComplete();

    // Script runs; PgSessionScript.cpp.
    void scriptPump();
    [[nodiscard]] bool scriptReadResults(bool& yielded);
    void scriptOnResult(PgResultPtr result);
    void scriptCollectRows(const core::sql::ScriptStatement& statement, const PGresult* result);
    void scriptStatementDone(const core::sql::ScriptStatement& statement, const PGresult* result);
    void scriptOnSync();
    void scriptSendMore();
    [[nodiscard]] bool scriptSend(const QByteArray& sql, int kind);
    [[nodiscard]] bool scriptSync();
    void scriptMaybeEnd();
    void scriptSelectRowMode();
    void scriptRequestServerCancel();
    void scriptEmitProgress();
    // COPY FROM STDIN; PgSessionCopy.cpp.
    using CopyState = PgCopyState;
    void copyPump();
    [[nodiscard]] bool copyStart();
    [[nodiscard]] bool copySend();
    void copyRead();
    void copyFinish();
    void copyAbandon(const core::Error& error);

    /// The 100 ms tick: progress, and a repeated cancel when one is owed.
    void scriptOnTick();
    /// libpq's notice receiver while a script runs. `session` is the PgSession.
    static void scriptOnNotice(void* session, const PGresult* notice);
    void scriptRestoreNoticeReceiver();
    void scriptFinish(bool connectionUsable);
    /// Never pass a reference into the run itself: it is destroyed mid-call.
    void scriptAbandon(const core::Error& error);
    [[nodiscard]] ScriptSummary scriptSummary(ScriptOutcome outcome) const;
    [[nodiscard]] ScriptOutcome scriptSettledOutcome() const;

    void onConnectDeadline();
    void failOpen(core::Error error);
    void teardown();

    std::shared_ptr<ResultMemoryBudget> m_memoryBudget;
    PgConnPtr m_conn;
    ConnectionParameters m_parameters;
    ConnectionConfig m_config;
    Capabilities m_capabilities;

    State m_state = State::Disconnected;
    Pump m_pump = Pump::None;

    Channel m_main;

    /// The cancel request has a socket of its own, and the main query socket
    /// must keep being serviced while it is being polled. One shared pair of
    /// notifiers could not express that.
    Channel m_cancel;
#if BAZASHI_LIBPQ_ASYNC_CANCEL
    PgCancelConnPtr m_cancelConn;
#endif

    QTimer m_openDeadline;
    QTimer m_cancelDeadline;
    /// Batches a script run's progress to ten reports a second.
    QTimer m_scriptTick;
    QMetaObject::Connection m_legacyCancelConnection;

    Job m_job = Job::None;
    std::optional<Execution> m_execution;
    std::unique_ptr<PgScriptState> m_script;
    std::optional<CopyState> m_copy;
    /// The receiver a script run replaced, put back when it ends: outside a
    /// run this session behaves exactly as it did before.
    PQnoticeReceiver m_previousNoticeReceiver = nullptr;

    /// A tuples result that has been fetched from libpq but not yet fully
    /// converted. Retaining it across continuations is what allows the reactor
    /// to yield mid-result: without it, a large chunk would have to be
    /// converted in one uninterruptible pass, and a queued cancel() would wait
    /// behind it.
    PgResultPtr m_pendingRows;
    int m_pendingRow = 0;
    bool m_continuationScheduled = false;

    /// True from the moment open() starts until opened() or openFailed() has
    /// been emitted. Inferring "an open is in flight" from the state machine
    /// looked equivalent and was not: libpq reports some failures -- an
    /// unresolvable host is the usual one -- synchronously from
    /// PQconnectStartParams, before the state has moved to Connecting, and the
    /// error was silently swallowed.
    bool m_openInFlight = false;
    bool m_catalogOnly = false;
    /// The session's transaction state as of the last completed statement.
    TransactionState m_transactionState = TransactionState::Unknown;

    std::vector<SetupStep> m_setupSteps;
    std::size_t m_setupIndex = 0;
    core::Error m_setupError;
};

} // namespace bazashi::db::pg

Q_DECLARE_METATYPE(bazashi::db::pg::PgSession::State)
