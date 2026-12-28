// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

#include <deque>
#include <memory>
#include <optional>

#include "app/ColumnFacts.h"
#include "core/Error.h"
#include "core/QuerySourceSpan.h"
#include "db/api/Capabilities.h"
#include "db/api/ConnectionConfig.h"
#include "db/api/QueryEvents.h"
#include "db/api/ResultChunk.h"
#include "db/api/RowEdit.h"
#include "db/api/RowImport.h"
#include "db/api/TableQuery.h"

class QThread;

namespace bazashi::db::pg {
class PgSession;
}

namespace bazashi::app {

class SshTunnel;

/// One saved connection, and the sessions it owns.
///
/// Lives on the GUI thread; its sessions live on database I/O threads. Every
/// call across that boundary is a queued invocation, and every result comes
/// back as a queued signal. The PGconn is never exposed -- libpq forbids
/// concurrent manipulation of one connection, and making that structural beats
/// documenting it.
///
/// Two sessions, deliberately:
///
///   query      user statements from editor tabs
///   metadata   catalog queries for the sidebar
///
/// so that expanding a schema never waits behind a running query. That is the
/// single most common way a database client feels broken.
///
/// The consequence is that two tabs on one connection serialize. This class
/// makes that visible rather than hiding it: a second execution is reported as
/// queued, with its position, and can be dropped from the queue without ever
/// reaching the server.
class Connection : public QObject {
    Q_OBJECT

public:
    explicit Connection(db::ConnectionConfig config, QObject* parent = nullptr);
    ~Connection() override;

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    [[nodiscard]] const db::ConnectionConfig& config() const noexcept { return m_config; }

    /// Where a session of this connection actually connects: through the SSH
    /// tunnel's local port when there is one. Empty unless the connection is
    /// open. A script run opens its own session here (ADR-0014), and the
    /// tunnel it rides on lives exactly as long as this connection stays open.
    [[nodiscard]] std::optional<db::ConnectionConfig> sessionTarget() const;
    [[nodiscard]] const db::Capabilities& capabilities() const noexcept { return m_capabilities; }
    [[nodiscard]] bool isOpen() const noexcept { return m_open; }
    [[nodiscard]] int queuedCount() const noexcept { return static_cast<int>(m_queue.size()); }
    [[nodiscard]] bool isBusy() const noexcept { return m_running != 0; }

    /// Opens the connection, raising an SSH tunnel first when the config asks
    /// for one. The sessions then target the local end of the forward; the
    /// config keeps saying where the database really is.
    void open(const QString& password);
    void close();

    /// Where the query session stands. Reported by the server after every
    /// statement, never inferred from the SQL.
    [[nodiscard]] db::TransactionState transactionState() const noexcept {
        return m_transactionState;
    }

    /// Ends an open transaction. Both go through the ordinary queue, so they
    /// wait their turn behind a running statement and report like any other
    /// execution. Returns 0 when there is no transaction to end.
    quint64 commit();
    quint64 rollback();

    /// Replaces the stored configuration after the user edits it.
    ///
    /// Only the description of the connection changes; an open session keeps
    /// the parameters it was opened with. Ask db::requiresReconnect() whether
    /// the edit needs a new session, and say so rather than pretending a live
    /// connection quietly moved to another host.
    void applyConfig(db::ConnectionConfig config);

    /// Queues one statement and returns its execution id immediately. The id is
    /// how everything afterwards -- results, cancellation, the status strip --
    /// refers to this run.
    quint64 execute(const QString& sql, const core::QuerySourceSpan& span);

    /// Queues a statement with bound parameters. Used by the browse view,
    /// whose filter values are user input and never reach the parser.
    quint64 executeBound(const QString& sql,
                         QList<std::optional<QByteArray>> parameters,
                         db::ResultLimits resultLimits = {});

    /// Runs a catalog query on the metadata session, which never queues behind
    /// user statements.
    quint64 executeMetadata(const QString& sql);
    quint64 executeMetadata(const db::BoundStatement& statement);

    /// A catalog-or-count query with bound parameters, on the metadata
    /// session. The browse view's row count runs here so it does not queue
    /// behind the page of rows it is counting.
    quint64 executeMetadataBound(const QString& sql, QList<std::optional<QByteArray>> parameters);

    // --- browsing ----------------------------------------------------------
    //
    // The browse view describes a page and asks for it. Composing the SQL is
    // this side of the adapter boundary because the quoting, the paging syntax
    // and the pattern-escaping are all engine specific -- and because the
    // layering test will not let the interface reach into db/pg to do it.

    /// Runs one page of a relation on the query session.
    quint64 browsePage(const db::TableQuery& query);

    /// Counts the rows the same filters match, on the metadata session.
    quint64 browseCount(const db::TableQuery& query);

    /// The unpaged form of a browse query, for an export that streams every
    /// row to a file. Composed here because the interface links no db/pg.
    [[nodiscard]] static db::BoundStatement selectAllStatement(const db::TableQuery& query);

    // --- editing -----------------------------------------------------------

    /// Applies queued grid edits inside a transaction.
    ///
    /// Every statement must affect exactly one row. Zero means the row changed
    /// underneath the user; more than one means the identity was not unique
    /// after all. Either is a reason to roll the whole set back rather than to
    /// commit part of it, so this drives the transaction itself instead of
    /// handing the caller a list of statements and hoping.
    ///
    /// Reports `editsApplied` or `editsFailed`. Returns false when the plan
    /// was refused before anything was sent.
    bool applyChanges(const db::ChangeSet& changes);

    /// The statements `applyChanges` would send, without sending them. For the
    /// preview: the interface shows what will run, and asking the same layer
    /// that would run it is what keeps the two from drifting apart.
    [[nodiscard]] static db::EditPlan previewChanges(const db::ChangeSet& changes);

    // --- importing ---------------------------------------------------------

    /// Inserts rows from `source` into `target`, inside one transaction.
    ///
    /// All rows or none. A file that stops importing halfway leaves a table
    /// nobody can reason about -- neither the old contents nor the new ones --
    /// and the row that failed is usually the one worth reading about.
    ///
    /// The rows stream through one `COPY … FROM STDIN`, which must report
    /// exactly the number of rows sent. Fewer means a rule or trigger silently
    /// dropped some, which is a different table than the file describes, so
    /// the whole import is rolled back rather than committed as a partial
    /// success.
    ///
    /// The connection holds `source` until the import ends. Reports
    /// `importProgress`, then `importFinished` or `importFailed`. Returns
    /// false when nothing was sent.
    bool importRows(const db::ImportTarget& target,
                    std::shared_ptr<db::ImportSource> source,
                    int rowsPerBlock = kDefaultImportBatch);

    /// The statement `importRows` would send for one batch, without sending
    /// it. For the preview: the interface shows what will run, and asking the
    /// same layer that would run it is what keeps the two from drifting apart.
    [[nodiscard]] static db::ImportPlan previewImport(const db::ImportTarget& target,
                                                      const QList<db::ImportRow>& rows);

    [[nodiscard]] bool isImporting() const noexcept { return m_importStage != ImportStage::Idle; }

    /// Rows read from the source and sent as one block of COPY data. The file
    /// is parsed on this thread, so a block is kept small enough to parse
    /// between two frames; COPY itself makes no round trip per block.
    static constexpr int kDefaultImportBatch = 2000;

    /// A table name quoted for this engine, for an export's INSERT statements.
    /// Here rather than in the interface because quoting is engine-specific.
    [[nodiscard]] static QString quotedTableName(const QString& schema, const QString& relation);

    [[nodiscard]] bool isApplyingChanges() const noexcept { return m_editStage != EditStage::Idle; }

    // --- schema browsing ---------------------------------------------------
    //
    // The interface asks for "the schemas" rather than composing catalog SQL
    // itself. That keeps engine-specific knowledge on this side of the adapter
    // boundary, so the sidebar does not have to change when a second engine
    // arrives.

    /// The databases on this server, for the database picker.
    quint64 requestDatabases();

    quint64 requestSchemas();

    /// Every relation and column name, for the editor's suggestions. One query
    /// on the metadata session, honouring the connection's chosen schemas.
    quint64 requestCompletionCatalog();

    /// Every schema on the server, ignoring this connection's own choice.
    ///
    /// The picker has to offer the schemas that are currently hidden -- a
    /// dialog that only listed what is already shown could never add one back.
    quint64 requestAllSchemas();
    quint64 requestRelations(const QString& schema);
    quint64 requestColumns(const QString& schema, const QString& relation);

    /// A relation's indexes and constraints, for the structure view.
    quint64 requestIndexes(const QString& schema, const QString& relation);
    quint64 requestConstraints(const QString& schema, const QString& relation);

    /// The foreign keys leaving a relation, for cell-level navigation.
    quint64 requestForeignKeys(const QString& schema, const QString& relation);

    /// Everything a relation's CREATE script needs, as one row holding one
    /// JSON document. One statement, so the script describes one snapshot.
    /// Read it with `parseTableDefinition`.
    quint64 requestTableDefinition(const QString& schema, const QString& relation);

    // --- result headers ----------------------------------------------------

    /// Asks the catalog for the types and keys of a result's columns, on the
    /// metadata session, so the rows never wait for it.
    ///
    /// At most two catalog queries -- one for the types, one for the keys of
    /// every table in the result -- and only for what this connection has not
    /// already asked about, so another page of the same result asks nothing.
    /// Returns true when a lookup is on its way; `columnFactsArrived` follows.
    /// A lookup that fails leaves the facts unknown and says nothing: a
    /// header without a type is what the user had before, not an error.
    bool requestColumnFacts(const QList<db::ColumnMeta>& columns);

    /// Whatever is known about `columns`, one entry per column.
    [[nodiscard]] QList<ColumnFacts> columnFacts(const QList<db::ColumnMeta>& columns) const {
        return m_columnFacts.factsFor(columns);
    }

    /// Catalog queries `requestColumnFacts` has sent, for tests that prove a
    /// second page sends none.
    [[nodiscard]] int columnFactQueryCount() const noexcept { return m_columnFactQueries; }

    /// A bounded preview query for a relation, with both identifiers quoted.
    ///
    /// Static today because PostgreSQL is the only engine; callers already say
    /// `connection->previewStatement(...)`, so this becomes an instance method
    /// without touching any of them when a second adapter needs connection
    /// state to answer.
    [[nodiscard]] static QString previewStatement(const QString& schema, const QString& relation);

    /// Cancels a running or queued execution. A queued one is simply dropped:
    /// sending a cancel for a statement the server has never seen would be
    /// meaningless.
    void cancel(quint64 executionId);

signals:
    /// Every queued change committed. `rowsAffected` is the total.
    void editsApplied(int rowsAffected);

    /// Nothing was committed. The transaction has been rolled back, or was
    /// never opened.
    void editsFailed(bazashi::core::Error error);

    /// Rows committed so far by an import. Emitted per batch, so a long import
    /// is visibly moving rather than apparently hung.
    void importProgress(qint64 rows);
    void importFinished(qint64 rows);
    void importFailed(bazashi::core::Error error);

    /// The query session entered or left a transaction. Everything showing the
    /// connection re-reads it: the state belongs to the session, so every tab
    /// on this connection is inside the same transaction.
    void transactionStateChanged(bazashi::db::TransactionState state);

    /// The stored configuration was edited. Anything showing the connection's
    /// name, environment or icon re-reads it.
    void configChanged();

    void opened();
    void openFailed(bazashi::core::Error error);
    void closed();

    /// The link went away on its own. `closed()` follows, so anything that
    /// only cares about "no longer usable" can listen to that alone.
    void connectionLost(bazashi::core::Error error);

    /// Emitted when an execution cannot start immediately. `position` is
    /// 1-based, so the UI can say "waiting, 2 ahead" rather than looking hung.
    void executionQueued(quint64 executionId, int position);
    void executionStarted(quint64 executionId);

    void resultStarted(quint64 executionId, QList<bazashi::db::ColumnMeta> columns);
    void rowsChunk(quint64 executionId, bazashi::db::ResultChunkPtr chunk);
    void resultFinished(quint64 executionId, bazashi::db::CommandSummary summary);

    /// A `requestColumnFacts` lookup finished. Anything showing a result on
    /// this connection asks `columnFacts` again.
    void columnFactsArrived();

private:
    struct Pending {
        db::ExecuteRequest request;
        qint64 queuedAtNs = 0;
    };

    db::pg::PgSession* createSession(QThread* thread, bool isQuerySession);
    /// `isQuerySession` decides whose transaction state counts: the metadata
    /// session runs catalog queries and is always idle, so letting its results
    /// set the state would clear the indicator the moment the sidebar refreshed.
    void wireSession(db::pg::PgSession* session, bool isQuerySession);
    void setTransactionState(db::TransactionState state);
    void pumpMetadataQueue();

    /// A catalog lookup for result headers: what it asked about, and the rows
    /// so far.
    struct ColumnFactLookup {
        bool keys = false;
        QList<unsigned int> tables;
        QList<db::ResultChunkPtr> chunks;
    };
    void finishColumnFactLookup(quint64 executionId, const db::CommandSummary& summary);

    /// Where an edit transaction has got to. Explicit because the sequence is
    /// BEGIN, then one statement per change, then COMMIT -- and any of them
    /// can fail, at which point the answer is always ROLLBACK.
    enum class EditStage : std::uint8_t { Idle, Beginning, Applying, Committing, RollingBack };

    /// Where an import transaction has got to: BEGIN, one COPY fed from the
    /// source as the session asks for more, then COMMIT -- or ROLLBACK.
    enum class ImportStage : std::uint8_t { Idle, Beginning, Copying, Committing, RollingBack };

    void advanceImport(quint64 executionId, const db::CommandSummary& summary);
    void failImport(core::Error error);
    void startImportCopy();
    /// The session has sent the previous block: pull the next and send it, or
    /// end the COPY -- with a reason, when the source failed.
    void feedImportCopy(quint64 copyId);

    void advanceEdit(quint64 executionId, const db::CommandSummary& summary);
    void failEdit(core::Error error);
    void sendNextEdit();
    quint64 endTransaction(const QString& statement);
    void pumpQueue();
    void finishExecution(quint64 executionId, const db::CommandSummary& summary);

    db::ConnectionConfig m_config;
    /// Held open for as long as the connection is. Closing it drops the
    /// forward, so a stale tunnel cannot outlive the thing that needed it.
    std::unique_ptr<SshTunnel> m_tunnel;
    db::Capabilities m_capabilities;

    db::pg::PgSession* m_query = nullptr;
    db::pg::PgSession* m_metadata = nullptr;

    bool m_open = false;
    /// How many of the two sessions have reported themselves open. Both must be
    /// ready before the connection is usable, or the sidebar would try to run
    /// catalog queries against a session that has not finished connecting.
    int m_openedSessions = 0;
    bool m_openFailed = false;

    db::TransactionState m_transactionState = db::TransactionState::Unknown;

    EditStage m_editStage = EditStage::Idle;
    db::EditPlan m_editPlan;
    int m_editIndex = 0;
    int m_editRowsAffected = 0;
    quint64 m_editExecution = 0;
    core::Error m_editError;

    ImportStage m_importStage = ImportStage::Idle;
    db::ImportTarget m_importTarget;
    std::shared_ptr<db::ImportSource> m_importSource;
    int m_importBatchRows = kDefaultImportBatch;
    /// Rows handed to the COPY so far: what the server must report at the end.
    qint64 m_importRows = 0;
    quint64 m_importExecution = 0;
    core::Error m_importError;
    quint64 m_nextExecutionId = 1;
    quint64 m_running = 0;
    std::deque<Pending> m_queue;

    /// The metadata session runs one statement at a time too, so catalog
    /// queries queue among themselves -- just never behind a user statement,
    /// which is the whole point of the second session.
    quint64 m_metadataRunning = 0;
    std::deque<Pending> m_metadataQueue;

    ColumnFactsCache m_columnFacts;
    QHash<quint64, ColumnFactLookup> m_columnFactLookups;
    int m_columnFactQueries = 0;
};

} // namespace bazashi::app
