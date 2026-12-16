// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDateTime>
#include <QFile>
#include <QObject>
#include <QString>

#include <atomic>
#include <cstdint>
#include <memory>

#include "core/Error.h"
#include "core/sql/ScriptCheck.h"
#include "core/sql/ScriptSplitter.h"
#include "db/api/ConnectionConfig.h"
#include "db/api/ScriptRun.h"

class QThread;

namespace bazashi::db::pg {
class PgSession;
}

namespace bazashi::app {

/// What a file looked like when it was checked. A run refuses a file that no
/// longer matches: the check is a promise about those bytes, not about
/// whatever the path holds now.
struct ScriptFileStamp {
    qint64 size = -1;
    QDateTime modified;

    [[nodiscard]] static ScriptFileStamp of(const QString& path);
    [[nodiscard]] bool operator==(const ScriptFileStamp& other) const {
        return size == other.size && modified == other.modified;
    }
};

/// Reads the file a second time, during the run, and feeds the session.
///
/// Lives on a thread of its own and answers the session's scriptWantsInput
/// directly, so a 50 MB file streams from disk to socket without one byte of
/// it passing through the GUI thread. Re-applies every refusal the check made:
/// the file is trusted for nothing between the two passes.
class ScriptReader : public QObject {
    Q_OBJECT

public:
    /// About this much statement text per batch. Statements are never split,
    /// so one larger statement makes a larger batch.
    static constexpr qsizetype kBatchBytes = qsizetype{1} << 20;

    ScriptReader(QString path,
                 ScriptFileStamp stamp,
                 db::pg::PgSession* session,
                 quint64 runId,
                 core::sql::ScriptSplitter::Limits limits);

public slots:
    void onWantsInput(quint64 runId);

signals:
    /// The run cannot go on: the reader has already asked the session to
    /// cancel, which rolls back.
    void failed(bazashi::core::Error error);

private:
    void fail(core::Error error);

    QString m_path;
    ScriptFileStamp m_stamp;
    db::pg::PgSession* m_session;
    quint64 m_runId;
    QFile m_file;
    core::sql::ScriptSplitter m_splitter;
    QByteArray m_buffer;
    qint64 m_bytes = 0;
    bool m_opened = false;
    bool m_done = false;
};

/// One run of one SQL file: check it, then run it on a session of its own.
///
/// The session is opened for the run and closed after it (ADR-0014): a run
/// holds a transaction open for as long as the file takes, and the
/// connection's query session must stay free for everything else meanwhile.
///
/// Lives on the GUI thread. The check runs on a worker thread, statements are
/// read on another, and the session on a database I/O thread.
class ScriptRun : public QObject {
    Q_OBJECT

public:
    enum class Stage : std::uint8_t {
        Idle,
        Checking,
        /// The check passed; start() may be called.
        Checked,
        /// The check found a reason the file cannot run, or could not read it.
        Refused,
        Connecting,
        Running,
        Finished,
    };

    /// `target` is where the session connects -- through the SSH tunnel when
    /// there is one, which is why it comes from Connection::sessionTarget()
    /// rather than the stored configuration.
    ScriptRun(QString path, db::ConnectionConfig target, QObject* parent = nullptr);
    ~ScriptRun() override;

    ScriptRun(const ScriptRun&) = delete;
    ScriptRun& operator=(const ScriptRun&) = delete;

    [[nodiscard]] Stage stage() const noexcept { return m_stage; }
    [[nodiscard]] const QString& path() const noexcept { return m_path; }
    [[nodiscard]] const core::sql::ScriptCheck& checkResult() const noexcept { return m_check; }

    /// Reads the whole file on a worker thread. `countKinds` adds the
    /// statement-kind summary a production confirmation shows.
    void check(bool countKinds);

    /// Opens the session and runs the checked file. `tuning` carries window
    /// sizes and result caps; its runId and mode are replaced. Allowed again
    /// after a run finishes -- a dry run, then Commit -- as long as the file
    /// still matches what was checked.
    void start(db::ScriptMode mode,
               const QString& password,
               db::ScriptRunRequest tuning = db::ScriptRunRequest());

    /// Where the next start() connects. The panel checks a file before the
    /// connection has to be open, and a tunnel's local port changes when it is
    /// reopened, so the target is taken at the last moment. Ignored while a
    /// run is connecting or running.
    void setTarget(db::ConnectionConfig target);

    /// Stops a check, or a run -- which then rolls back. Too late once COMMIT
    /// has been sent; the run then finishes with whatever COMMIT said.
    void cancel();

signals:
    void checkProgress(qint64 bytesRead, qint64 totalBytes);
    void checked(const bazashi::core::sql::ScriptCheck& result);
    /// The session is open and BEGIN is on its way.
    void started();
    void progress(const bazashi::db::ScriptProgress& progress);
    /// Exactly once per start(), including one refused before connecting.
    void finished(const bazashi::db::ScriptSummary& summary);

private:
    void onChecked(core::sql::ScriptCheck result);
    void onScriptFinished(quint64 runId, db::ScriptSummary summary);
    void finishWithoutRunning(core::Error error, db::ScriptOutcome outcome);
    void stopReader();
    void releaseSession(bool blocking);

    QString m_path;
    db::ConnectionConfig m_target;
    Stage m_stage = Stage::Idle;

    core::sql::ScriptCheck m_check;
    /// Set only by a check that passed. Not m_check.ok(): a check that never
    /// ran is "ok" too, having found nothing.
    bool m_checkPassed = false;
    ScriptFileStamp m_stamp;
    std::atomic<bool> m_cancelCheck{false};
    std::unique_ptr<QThread> m_checkThread;

    quint64 m_runId = 0;
    db::pg::PgSession* m_session = nullptr;
    std::unique_ptr<QThread> m_readerThread;
    core::Error m_readerError;
};

} // namespace bazashi::app
