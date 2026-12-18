// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QList>
#include <QMetaType>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/Error.h"
#include "core/ScriptLog.h"
#include "core/ScriptNotices.h"
#include "core/sql/ScriptSplitter.h"
#include "db/api/ResultChunk.h"
#include "db/api/ResultMemory.h"

namespace bazashi::db {

/// Whether a script run keeps what it did.
enum class ScriptMode : std::uint8_t {
    /// Every statement runs, inside one transaction that is always rolled back.
    /// The default, because it answers "would this work?" without an answer
    /// that cannot be taken back.
    DryRun,
    /// COMMIT, sent only when every statement succeeded.
    Commit,
};

/// How a script run is sent. The defaults are what the application uses; tests
/// shrink them to put window edges where they want them.
struct ScriptRunRequest {
    quint64 runId = 0;
    ScriptMode mode = ScriptMode::DryRun;

    /// A window ends with a pipeline sync, which is when the server flushes the
    /// results it has buffered. Larger windows mean fewer syncs; smaller ones
    /// mean progress arrives sooner. A window also ends at `windowBytes`, so a
    /// file of huge INSERTs does not put 256 of them in flight at once.
    int windowStatements = 256;
    std::size_t windowBytes = std::size_t{4} * 1024U * 1024U;
    /// Windows sent and not yet acknowledged. Two keeps the server busy while
    /// the results of the previous window are being read.
    int windowsInFlight = 2;

    /// A SELECT inside a script is kept to this many rows; the rest are read
    /// and discarded. A script is not where anyone browses a table.
    ResultLimits selectLimits{.maxBytes = std::size_t{16} * 1024U * 1024U, .maxRows = 1000U};
    /// How many SELECT results are kept, newest first. Older ones are dropped,
    /// which returns their rows to the shared budget.
    int keptResults = 20;
    int chunkRows = 1000;
};

/// How much of its statement a ScriptResult keeps: enough to name the result
/// and show it in a tooltip, without holding the statement itself.
inline constexpr qsizetype kStatementHeadBytes = 2048;

/// The first `maxBytes` of a UTF-8 statement, never ending inside a character.
[[nodiscard]] QByteArray statementHead(QByteArrayView text,
                                       qsizetype maxBytes = kStatementHeadBytes);

/// A SELECT that ran inside a script, as far as it was kept.
struct ScriptResult {
    qint64 ordinal = 0;
    qint64 line = 0;
    QList<ColumnMeta> columns;
    std::vector<ResultChunkPtr> chunks;
    /// The statement's first kStatementHeadBytes, UTF-8, for its title. Only
    /// the start: twenty kept results of a 30 MB INSERT ... SELECT would
    /// otherwise hold 600 MB of SQL nobody reads.
    QByteArray statementHead;
    quint64 rowsKept = 0;
    /// The statement returned more rows than were kept.
    bool truncated = false;
    /// statementHead is not the whole statement.
    bool statementCut = false;
};

/// What changed since the last progress report. Sent at most ten times a
/// second, whatever the statement rate: a GUI repainting per statement is the
/// slowest part of a 200,000-statement run.
struct ScriptProgress {
    /// Statements handed to libpq so far. Not "executed": a window in flight
    /// has been sent and not yet answered.
    qint64 sent = 0;
    /// Statements the server has answered.
    qint64 done = 0;
    /// The run's own backend, for asking the server what it is waiting on.
    int backendPid = 0;
    /// The log since the previous report. Merge it; do not replace with it.
    core::ScriptLog log;
    /// Notices and warnings since the previous report. Merge these too.
    core::ScriptNotices notices;
    /// SELECT results completed since the previous report, oldest first, at
    /// most `keptResults` of them.
    std::vector<ScriptResult> results;
    /// SELECT results completed since the previous report that are not in
    /// `results`: more than `keptResults` finished in between, and the oldest
    /// were dropped. Counted so that "only the newest are kept" can say how
    /// many were not.
    qint64 resultsNotKept = 0;
};

enum class ScriptOutcome : std::uint8_t {
    /// Every statement ran and COMMIT was acknowledged.
    Committed,
    /// Every statement ran, and the transaction was rolled back as asked:
    /// "checked, nothing saved".
    Checked,
    /// A statement, or the COMMIT itself, failed. Nothing was saved.
    Failed,
    /// Stopped on request. Nothing was saved.
    Cancelled,
    /// The connection went away after COMMIT was sent and before it was
    /// acknowledged. Whether it committed cannot be known from here, and
    /// guessing either way would be the worst possible answer.
    CommitUnknown,
    /// The transaction ended in the middle of the script. The splitter refuses
    /// every statement that does this, so reaching here means something got
    /// past it -- and statements after that point ran in transactions of their
    /// own and may have been saved.
    TransactionEnded,
    /// Nothing was sent: the session was busy, or not open.
    NotRun,
};

/// The statement that stopped a run.
struct ScriptFailure {
    qint64 ordinal = 0;
    /// The file line the server's error position points at, or the
    /// statement's first line when it gave none.
    qint64 line = 0;
    /// The statement as sent. The only statement text a run retains.
    QByteArray statement;
};

struct ScriptSummary {
    ScriptOutcome outcome = ScriptOutcome::NotRun;
    core::Error error;
    /// Set when one statement can be blamed. A failed COMMIT -- a deferred
    /// constraint, say -- has no statement of its own in the file.
    std::optional<ScriptFailure> failure;
    qint64 sent = 0;
    qint64 done = 0;
    std::chrono::microseconds elapsed{0};
};

[[nodiscard]] const char* toString(ScriptOutcome outcome) noexcept;

using ScriptStatements = std::vector<core::sql::ScriptStatement>;

} // namespace bazashi::db

Q_DECLARE_METATYPE(bazashi::db::ScriptRunRequest)
Q_DECLARE_METATYPE(bazashi::db::ScriptProgress)
Q_DECLARE_METATYPE(bazashi::db::ScriptSummary)
Q_DECLARE_METATYPE(bazashi::db::ScriptStatements)
