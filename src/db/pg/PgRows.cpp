// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgRows.h"

#include <algorithm>
#include <utility>

namespace bazashi::db::pg {

QList<ColumnMeta> columnsOf(const PGresult* result) {
    const int columnCount = PQnfields(result);
    QList<ColumnMeta> columns;
    columns.reserve(columnCount);
    for (int column = 0; column < columnCount; ++column) {
        ColumnMeta meta;
        const char* name = PQfname(result, column);
        meta.name = name != nullptr ? QString::fromUtf8(name) : QString();
        meta.typeOid = PQftype(result, column);
        meta.typeModifier = PQfmod(result, column);
        meta.tableOid = PQftable(result, column);
        meta.columnAttNum = PQftablecol(result, column);
        meta.format = PQfformat(result, column);
        columns.append(meta);
    }
    return columns;
}

ConvertedRows convertRows(PGresult* result,
                          int& row,
                          const ResultLimits& limits,
                          const RowAccounting& accounting,
                          const std::shared_ptr<ResultMemoryBudget>& budget) {
    ConvertedRows converted;
    const int totalRows = PQntuples(result);
    const int columnCount = PQnfields(result);
    const std::size_t cellBytes = static_cast<std::size_t>(columnCount) * sizeof(Cell);
    int rows = 0;
    std::size_t payloadBytes = 0;
    std::size_t storageBytes = sizeof(ResultChunk);

    while (row + rows < totalRows && rows < kMaxRowsPerActivation) {
        if (limits.maxRows != 0 &&
            accounting.rowsDelivered + static_cast<quint64>(rows) >= limits.maxRows) {
            converted.limitReason = QStringLiteral("Result row limit reached (%1 rows).")
                                        .arg(static_cast<qulonglong>(limits.maxRows));
            break;
        }
        std::size_t rowPayload = 0;
        for (int column = 0; column < columnCount; ++column) {
            rowPayload +=
                static_cast<std::size_t>(std::max(0, PQgetlength(result, row + rows, column)));
        }
        const std::size_t nextStorage = storageBytes + cellBytes + rowPayload;
        if (nextStorage > budget->limitBytes() ||
            (limits.maxBytes != 0 && (accounting.bytesDelivered > limits.maxBytes ||
                                      nextStorage > limits.maxBytes - accounting.bytesDelivered))) {
            converted.limitReason = QStringLiteral("Result memory limit reached.");
            break;
        }
        storageBytes = nextStorage;
        payloadBytes += rowPayload;
        ++rows;
        // One wide row may exceed the activation budget, but only after
        // passing both the result and shared live-memory limits above.
        if (payloadBytes >= kMaxBytesPerActivation) {
            break;
        }
    }

    if (rows == 0) {
        return converted;
    }

    auto reservation = ResultMemoryReservation::acquire(budget, storageBytes);
    if (!reservation) {
        converted.limitReason = QStringLiteral("Memory limit for open results reached.");
        return converted;
    }
    auto chunk = std::make_shared<ResultChunk>(columnCount, std::move(*reservation));
    chunk->reserve(rows, payloadBytes);
    for (int converting = 0; converting < rows; ++converting) {
        for (int column = 0; column < columnCount; ++column) {
            if (PQgetisnull(result, row, column) != 0) {
                chunk->appendNull();
            } else {
                chunk->appendValue(PQgetvalue(result, row, column),
                                   PQgetlength(result, row, column),
                                   PQfformat(result, column) == 1);
            }
        }
        ++row;
    }
    converted.chunk = ResultChunkPtr(std::move(chunk));
    converted.rows = rows;
    converted.storageBytes = storageBytes;
    return converted;
}

} // namespace bazashi::db::pg
