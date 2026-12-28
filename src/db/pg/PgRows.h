// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>

#include <libpq-fe.h>

#include <cstddef>
#include <memory>

#include "db/api/ResultChunk.h"
#include "db/api/ResultMemory.h"

namespace bazashi::db::pg {

/// Work converted in one pass of the reactor before yielding to the event loop.
///
/// The point is not throughput, it is responsiveness: a queued cancel() cannot
/// be serviced while a thread is inside a conversion loop, so the loop has to
/// end and come back. A single cell larger than the byte budget is an explicit
/// exception -- the current row is always finished, or one wide value would
/// make no progress at all.
inline constexpr int kMaxRowsPerActivation = 2000;

/// The server has gone into COPY mode. PQgetResult answers the same thing for
/// as long as it is asked, so a loop that does not handle this never ends.
[[nodiscard]] constexpr bool isCopyStatus(int status) {
    return status == PGRES_COPY_IN || status == PGRES_COPY_OUT || status == PGRES_COPY_BOTH;
}
inline constexpr std::size_t kMaxBytesPerActivation = 1U << 20U;

/// Column metadata for a tuples result.
[[nodiscard]] QList<ColumnMeta> columnsOf(const PGresult* result);

/// What one result has delivered so far, for the cumulative limits.
struct RowAccounting {
    quint64 rowsDelivered = 0;
    std::size_t bytesDelivered = 0;
};

/// One pass of conversion.
struct ConvertedRows {
    /// Null when no row was converted.
    ResultChunkPtr chunk;
    int rows = 0;
    std::size_t storageBytes = 0;
    /// Set when a limit stopped conversion before the result's end.
    QString limitReason;
};

/// Converts rows of `result` from `row` onwards into one sealed chunk,
/// advancing `row` past what it converted.
///
/// Bounded by kMaxRowsPerActivation and kMaxBytesPerActivation, by `limits`
/// given what `accounting` says was already delivered, and by the shared
/// budget. Lengths are inspected before anything is allocated or copied: a
/// wide value must never be copied first and only then found to exceed a limit.
[[nodiscard]] ConvertedRows convertRows(PGresult* result,
                                        int& row,
                                        const ResultLimits& limits,
                                        const RowAccounting& accounting,
                                        const std::shared_ptr<ResultMemoryBudget>& budget);

} // namespace bazashi::db::pg
