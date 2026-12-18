// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QElapsedTimer>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

#include "core/Error.h"
#include "core/ScriptLog.h"
#include "core/ScriptNotices.h"
#include "core/sql/ScriptSplitter.h"
#include "db/api/ScriptRun.h"
#include "db/pg/PgRows.h"

namespace bazashi::db::pg {

/// Everything one script run holds while it is in flight on a PgSession.
///
/// Private to the session: it is only in a header so that PgSession.h can hold
/// it by pointer without every includer of the session paying for it.
struct PgScriptState {
    /// What each queued libpq command was, in the order sent. Results come back
    /// in the same order, and this is the only way to know which is which:
    /// libpq does not label them.
    enum class Sent : std::uint8_t { Begin, Snapshot, Statement, Sync, Commit, Rollback };

    struct InFlight {
        Sent kind = Sent::Statement;
        /// Only for Statement. Held until its result arrives, so that an error
        /// can name its line and quote it; dropped as soon as it succeeds.
        core::sql::ScriptStatement statement;
    };

    enum class Phase : std::uint8_t {
        /// Sending statements and reading their results.
        Running,
        /// COMMIT or ROLLBACK has been sent. Nothing else will be.
        Ending,
    };

    ScriptRunRequest request;
    QElapsedTimer timer;
    /// When the last cancel was dispatched. A cancel that reaches the backend
    /// between two pipeline windows -- idle, waiting for the client -- is
    /// discarded by the server, so the next window would run in full; the
    /// tick sends it again while statements are still in flight. Kept beside
    /// `timer` rather than with the cancel flags: between bools it cost 32
    /// bytes of padding, which clang-tidy 18 rejects.
    QElapsedTimer cancelSentAt;
    Phase phase = Phase::Running;

    /// Statements received from the reader and not yet handed to libpq.
    std::deque<core::sql::ScriptStatement> queued;
    std::size_t queuedBytes = 0;
    bool inputRequested = false;
    bool inputEnded = false;

    std::deque<InFlight> inFlight;
    int syncsInFlight = 0;
    /// Commands sent since the last sync, statements among them, and their size.
    int windowItems = 0;
    int windowStatements = 0;
    std::size_t windowBytes = 0;
    /// Set by the first sync that shows a transaction open. Until then only one
    /// window is in flight: in pipeline mode, a statement outside a transaction
    /// block commits at the next sync, so nothing may be sent beyond the first
    /// window until BEGIN is known to have worked.
    bool transactionConfirmed = false;

    qint64 sent = 0;
    qint64 done = 0;
    qint64 reportedSent = -1;
    qint64 reportedDone = -1;
    core::ScriptLog log;
    /// Filled by the notice receiver, which libpq calls from inside
    /// PQisBusy and PQgetResult -- on this thread, so no lock is needed.
    core::ScriptNotices notices;

    /// The SELECT whose rows are arriving.
    std::optional<ScriptResult> current;
    RowAccounting accounting;
    quint64 rowsSeen = 0;
    /// Completed SELECTs not yet reported, at most keptResults of them.
    std::deque<ScriptResult> finished;
    /// Completed SELECTs dropped from `finished` since the last report.
    qint64 finishedDropped = 0;

    bool stopSending = false;
    /// The first error wins. A later "current transaction is aborted" would
    /// otherwise replace the message that explains what actually went wrong.
    core::Error error;
    std::optional<ScriptFailure> failure;
    bool beginFailed = false;
    bool transactionEnded = false;
    bool cancelRequested = false;
    bool cancelDispatchPending = false;

    std::optional<Sent> endSent;
    bool commitConfirmed = false;
    bool endFailed = false;
};

} // namespace bazashi::db::pg
