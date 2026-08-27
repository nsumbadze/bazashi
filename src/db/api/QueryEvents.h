// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QMetaType>

#include <chrono>

#include "core/QuerySourceSpan.h"
#include "db/api/ResultChunk.h"

namespace bazashi::db {

/// One statement, ready to send.
///
/// Exactly one statement: the caller has already picked it out of the editor,
/// and the extended protocol will reject anything else. See docs/adr/0009.
struct ExecuteRequest {
    /// Monotonic per session. Late results from a superseded execution are
    /// dropped by id rather than by state -- a cancel that arrives just as a
    /// query completes must not be able to discard the *next* query's rows.
    quint64 executionId = 0;

    QByteArray sql;

    /// Where the statement came from in the editor, so an error position can be
    /// mapped back to a caret. See core::QuerySourceSpan.
    core::QuerySourceSpan span;

    /// How long this request waited for the connection's query session. Filled
    /// in by whoever queued it; the session cannot know.
    std::chrono::microseconds queueWait{0};

    /// Rows per chunk. Also bounds how much work one pass of the reactor does.
    int chunkRows = 2000;
};

} // namespace bazashi::db

Q_DECLARE_METATYPE(bazashi::db::ExecuteRequest)
