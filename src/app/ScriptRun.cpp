// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/ScriptRun.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QThread>

#include <utility>

#include "app/DbIoPool.h"
#include "db/pg/PgSession.h"

namespace bazashi::app {
namespace {

quint64 nextRunId() {
    static std::atomic<quint64> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

core::Error fileChanged() {
    return core::Error(core::ErrorKind::Input,
                       QStringLiteral("The file changed after it was checked."))
        .withNextAction(QStringLiteral("Check it again, then run it."));
}

} // namespace

ScriptFileStamp ScriptFileStamp::of(const QString& path) {
    const QFileInfo info(path);
    if (!info.exists()) {
        return {};
    }
    return ScriptFileStamp{.size = info.size(), .modified = info.lastModified()};
}

// --- the reader ------------------------------------------------------------

ScriptReader::ScriptReader(QString path,
                           ScriptFileStamp stamp,
                           db::pg::PgSession* session,
                           quint64 runId,
                           core::sql::ScriptSplitter::Limits limits)
    : m_path(std::move(path)),
      m_stamp(std::move(stamp)),
      m_session(session),
      m_runId(runId),
      m_file(this),
      m_splitter(limits),
      m_buffer(kBatchBytes, Qt::Uninitialized) {}

void ScriptReader::onWantsInput(quint64 runId) {
    if (runId != m_runId || m_done) {
        return;
    }

    if (!m_opened) {
        m_file.setFileName(m_path);
        if (!m_file.open(QIODevice::ReadOnly)) {
            fail(
                core::Error(core::ErrorKind::Input,
                            QStringLiteral("Could not open the file: %1").arg(m_file.errorString()))
                    .withNextAction(QStringLiteral("Nothing was saved.")));
            return;
        }
        if (!(ScriptFileStamp::of(m_path) == m_stamp)) {
            fail(fileChanged());
            return;
        }
        m_opened = true;
    }

    db::ScriptStatements batch;
    qsizetype batchBytes = 0;
    bool atEnd = false;
    while (batchBytes < kBatchBytes && !atEnd) {
        const qint64 read = m_file.read(m_buffer.data(), m_buffer.size());
        if (read < 0) {
            fail(
                core::Error(core::ErrorKind::Input,
                            QStringLiteral("Could not read the file: %1").arg(m_file.errorString()))
                    .withNextAction(QStringLiteral("Nothing was saved.")));
            return;
        }
        if (read == 0) {
            atEnd = true;
            m_splitter.finish();
        } else {
            m_bytes += read;
            m_splitter.feed(QByteArrayView(m_buffer.constData(), static_cast<qsizetype>(read)));
        }
        while (std::optional<core::sql::ScriptStatement> statement = m_splitter.next()) {
            batchBytes += statement->text.size();
            batch.push_back(*std::move(statement));
        }
        // Read through one reference: clang-tidy 18 cannot tell that two calls
        // to refusal() return the same optional.
        if (const std::optional<core::sql::ScriptRefusal>& refusal = m_splitter.refusal();
            refusal) {
            fail(core::sql::refusalError(*refusal));
            return;
        }
    }

    // The last batch is held back until the file is known to be the one that
    // was checked, end to end. Everything sent so far is still inside the
    // transaction, and failing here rolls it back.
    if (atEnd && (m_bytes != m_stamp.size || !(ScriptFileStamp::of(m_path) == m_stamp))) {
        fail(fileChanged());
        return;
    }

    db::pg::PgSession* session = m_session;
    const quint64 id = m_runId;
    if (!batch.empty()) {
        QMetaObject::invokeMethod(
            session,
            [session, id, batch = std::move(batch)]() mutable {
                session->appendScriptStatements(id, std::move(batch));
            },
            Qt::QueuedConnection);
    }
    if (atEnd) {
        m_done = true;
        m_file.close();
        QMetaObject::invokeMethod(
            session, [session, id] { session->endScriptInput(id); }, Qt::QueuedConnection);
    }
}

void ScriptReader::fail(core::Error error) {
    m_done = true;
    m_file.close();
    db::pg::PgSession* session = m_session;
    const quint64 id = m_runId;
    QMetaObject::invokeMethod(
        session, [session, id] { session->cancelScript(id); }, Qt::QueuedConnection);
    emit failed(std::move(error));
}

// --- the run ---------------------------------------------------------------

ScriptRun::ScriptRun(QString path, db::ConnectionConfig target, QObject* parent)
    : QObject(parent),
      m_path(std::move(path)),
      m_target(std::move(target)) {}

ScriptRun::~ScriptRun() {
    m_cancelCheck = true;
    if (m_checkThread) {
        m_checkThread->wait();
    }
    // The reader first: it holds a pointer to the session.
    stopReader();
    releaseSession(/*blocking=*/true);
}

void ScriptRun::check(bool countKinds) {
    if (m_stage == Stage::Checking || m_stage == Stage::Connecting || m_stage == Stage::Running) {
        return;
    }
    m_stage = Stage::Checking;
    m_checkPassed = false;
    m_cancelCheck = false;
    m_stamp = ScriptFileStamp::of(m_path);

    const QString path = m_path;
    const qint64 totalBytes = m_stamp.size;
    m_checkThread.reset(QThread::create([this, path, totalBytes, countKinds] {
        core::sql::ScriptCheck result;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            result.readError = file.errorString();
        } else {
            QElapsedTimer sinceReport;
            sinceReport.start();
            result = core::sql::checkScript(
                file,
                {.countKinds = countKinds, .chunkBytes = qsizetype{1} << 20, .limits = {}},
                [this, totalBytes, &sinceReport](qint64 bytesRead) {
                    // Ten reports a second at most, like the run's progress.
                    if (sinceReport.elapsed() >= 100) {
                        sinceReport.restart();
                        QMetaObject::invokeMethod(
                            this,
                            [this, bytesRead, totalBytes] {
                                emit checkProgress(bytesRead, totalBytes);
                            },
                            Qt::QueuedConnection);
                    }
                },
                &m_cancelCheck);
        }
        // Posted to this object, which the destructor keeps alive until this
        // thread has finished: it waits for it.
        QMetaObject::invokeMethod(
            this,
            [this, result = std::move(result)]() mutable { onChecked(std::move(result)); },
            Qt::QueuedConnection);
    }));
    m_checkThread->start();
}

void ScriptRun::onChecked(core::sql::ScriptCheck result) {
    if (m_checkThread) {
        m_checkThread->wait();
        m_checkThread.reset();
    }
    // Checked against what it was when the check began: a file still being
    // written while it was read was checked in a state that no longer exists.
    if (result.ok() &&
        (result.bytes != m_stamp.size || !(ScriptFileStamp::of(m_path) == m_stamp))) {
        result.readError = QStringLiteral("The file changed while it was being checked.");
    }
    m_check = std::move(result);
    m_checkPassed = m_check.ok();
    m_stage = m_checkPassed ? Stage::Checked : Stage::Refused;
    emit checked(m_check);
}

void ScriptRun::start(db::ScriptMode mode, const QString& password, db::ScriptRunRequest tuning) {
    const bool ready = m_checkPassed && (m_stage == Stage::Checked || m_stage == Stage::Finished);
    if (!ready) {
        finishWithoutRunning(core::Error(core::ErrorKind::Internal,
                                         QStringLiteral("The file has not passed a check."))
                                 .withNextAction(QStringLiteral("Check it, then run it.")),
                             db::ScriptOutcome::NotRun);
        return;
    }
    if (mode == db::ScriptMode::Commit && m_target.readOnly) {
        // The server would refuse every write with 25006 anyway. Saying so
        // before connecting beats a run that fails on its first INSERT.
        finishWithoutRunning(
            core::Error(core::ErrorKind::Config,
                        QStringLiteral("This connection is read-only, so the script can only be "
                                       "checked. Its writes would fail with 25006."))
                .withNextAction(QStringLiteral("Run it as a check, or use a connection that "
                                               "may write.")),
            db::ScriptOutcome::NotRun);
        return;
    }
    if (!(ScriptFileStamp::of(m_path) == m_stamp)) {
        finishWithoutRunning(fileChanged(), db::ScriptOutcome::NotRun);
        return;
    }

    m_stage = Stage::Connecting;
    m_readerError = {};
    m_runId = nextRunId();
    db::ScriptRunRequest request = tuning;
    request.runId = m_runId;
    request.mode = mode;

    DbIoPool& pool = DbIoPool::shared();
    m_session = new db::pg::PgSession(nullptr, pool.resultMemoryBudget());
    m_session->moveToThread(pool.nextThread());
    db::pg::PgSession* session = m_session;

    m_readerThread = std::make_unique<QThread>();
    m_readerThread->setObjectName(QStringLiteral("bazashi-script-reader"));
    auto* reader =
        new ScriptReader(m_path, m_stamp, session, m_runId, core::sql::ScriptSplitter::Limits{});
    reader->moveToThread(m_readerThread.get());
    connect(m_readerThread.get(), &QThread::finished, reader, &QObject::deleteLater);
    // Session thread to reader thread directly; the GUI thread never sees a
    // statement.
    connect(session, &db::pg::PgSession::scriptWantsInput, reader, &ScriptReader::onWantsInput);
    connect(reader, &ScriptReader::failed, this, [this](const core::Error& error) {
        if (!m_readerError.isError()) {
            m_readerError = error;
        }
    });

    // Opened -> runScript on the session's own thread, without a detour
    // through this one.
    connect(session, &db::pg::PgSession::opened, session, [session, request] {
        session->runScript(request);
    });
    connect(session, &db::pg::PgSession::opened, this, [this] {
        if (m_stage == Stage::Connecting) {
            m_stage = Stage::Running;
            emit started();
        }
    });
    connect(session, &db::pg::PgSession::openFailed, this, [this](const core::Error& error) {
        stopReader();
        releaseSession(false);
        finishWithoutRunning(error, db::ScriptOutcome::NotRun);
    });
    connect(session,
            &db::pg::PgSession::scriptProgress,
            this,
            [this](quint64 runId, const db::ScriptProgress& update) {
                if (runId == m_runId) {
                    emit progress(update);
                }
            });
    connect(session, &db::pg::PgSession::scriptFinished, this, &ScriptRun::onScriptFinished);

    m_readerThread->start();
    const db::ConnectionConfig target = m_target;
    QMetaObject::invokeMethod(
        session,
        [session, target, password] { session->open(target, password); },
        Qt::QueuedConnection);
}

void ScriptRun::setTarget(db::ConnectionConfig target) {
    if (m_stage == Stage::Connecting || m_stage == Stage::Running) {
        return;
    }
    m_target = std::move(target);
}

void ScriptRun::cancel() {
    switch (m_stage) {
    case Stage::Checking:
        m_cancelCheck = true;
        return;
    case Stage::Connecting:
        // Nothing has been sent; closing the half-open session is the whole
        // of it.
        stopReader();
        releaseSession(false);
        finishWithoutRunning(core::Error(core::ErrorKind::Cancelled,
                                         QStringLiteral("The script was cancelled before it "
                                                        "started."))
                                 .withNextAction(QStringLiteral("Nothing was sent.")),
                             db::ScriptOutcome::Cancelled);
        return;
    case Stage::Running: {
        db::pg::PgSession* session = m_session;
        const quint64 id = m_runId;
        QMetaObject::invokeMethod(
            session, [session, id] { session->cancelScript(id); }, Qt::QueuedConnection);
        return;
    }
    case Stage::Idle:
    case Stage::Checked:
    case Stage::Refused:
    case Stage::Finished:
        return;
    }
}

void ScriptRun::onScriptFinished(quint64 runId, db::ScriptSummary summary) {
    if (runId != m_runId || m_stage == Stage::Finished) {
        return;
    }
    // A cancel the reader asked for is the reader's failure, not the user's
    // decision, and the summary says what actually went wrong.
    if (m_readerError.isError() && summary.outcome == db::ScriptOutcome::Cancelled) {
        summary.outcome = db::ScriptOutcome::Failed;
        summary.error = m_readerError;
    }
    stopReader();
    releaseSession(false);
    m_stage = Stage::Finished;
    emit finished(summary);
}

void ScriptRun::finishWithoutRunning(core::Error error, db::ScriptOutcome outcome) {
    m_stage = Stage::Finished;
    db::ScriptSummary summary;
    summary.outcome = outcome;
    summary.error = std::move(error);
    emit finished(summary);
}

void ScriptRun::stopReader() {
    if (!m_readerThread) {
        return;
    }
    m_readerThread->quit();
    m_readerThread->wait();
    m_readerThread.reset();
}

void ScriptRun::releaseSession(bool blocking) {
    if (m_session == nullptr) {
        return;
    }
    db::pg::PgSession* session = m_session;
    m_session = nullptr;
    disconnect(session, nullptr, this, nullptr);
    // Closed and destroyed on its own thread, where its socket notifiers live.
    // Closing mid-run is a rollback: the server ends an open transaction when
    // its connection goes.
    QMetaObject::invokeMethod(
        session,
        [session] {
            session->close();
            session->deleteLater();
        },
        blocking ? Qt::BlockingQueuedConnection : Qt::QueuedConnection);
}

} // namespace bazashi::app
