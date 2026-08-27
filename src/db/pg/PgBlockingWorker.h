// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>

#include "db/pg/PgRaii.h"

namespace bazashi::db::pg {

/// Runs the few libpq calls that genuinely block, off the reactor threads.
///
/// There is exactly one such call in v0.1: `PQcancel`, the pre-17 cancellation
/// API. It opens its own connection to the server and waits for it, which on a
/// shared I/O thread would freeze every other session assigned to that thread
/// while an unrelated query was being cancelled -- the precise failure the
/// bounded pool exists to avoid.
///
/// One worker thread serves every session, because cancels are rare and short.
/// The thread is created on first use, so a build against libpq 17 or newer
/// never starts it at all.
class PgBlockingWorker : public QObject {
    Q_OBJECT

public:
    /// The process-wide worker. Shut down via qAddPostRoutine, before Qt tears
    /// down the event dispatcher underneath it.
    [[nodiscard]] static PgBlockingWorker& shared();

    /// Sends a cancel request. Takes ownership of the token.
    ///
    /// A PGcancel is a snapshot of what is needed to ask the server to cancel;
    /// libpq documents it as safe to use from a thread other than the one
    /// owning the connection, which is what makes this possible at all.
    void requestCancel(quint64 executionId, PgCancelPtr cancel);

signals:
    /// Reports only that the request was *delivered*. Whether the query was
    /// actually cancelled is decided by the main connection producing SQLSTATE
    /// 57014, not by this.
    void cancelDispatched(quint64 executionId, bool delivered, QString errorMessage);

private:
    PgBlockingWorker();
    // Public so that the unique_ptr held by shared() can destroy it. The
    // constructor stays private: there is exactly one worker, obtained through
    // shared().
public:
    ~PgBlockingWorker() override;

private:
    void performCancel(quint64 executionId, PgCancelPtr cancel);

    class Thread;
    Thread* m_thread = nullptr;
};

} // namespace bazashi::db::pg
