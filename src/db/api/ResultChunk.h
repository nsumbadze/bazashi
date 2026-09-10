// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArrayView>
#include <QList>
#include <QMetaType>
#include <QString>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "core/Error.h"
#include "db/api/ResultMemory.h"
#include "db/api/TransactionState.h"

namespace bazashi::db {

/// Metadata for one result column, delivered once per result.
///
/// Carried by its own ResultStarted event rather than riding on the first chunk
/// of rows: a query that returns no rows still has columns, and inventing an
/// empty chunk purely to transport headers would be a special case in every
/// consumer.
struct ColumnMeta {
    QString name;
    unsigned int typeOid = 0;
    int typeModifier = -1;
    /// The table this column came from, when it came from exactly one. Zero for
    /// computed expressions. Needed later for editable grids and foreign-key
    /// navigation, so it is captured now while it is free.
    unsigned int tableOid = 0;
    int columnAttNum = 0;
    /// 0 for text, 1 for binary. Everything is requested as text in v0.1.
    int format = 0;
};

enum class CellFlag : std::uint8_t {
    None = 0,
    IsNull = 1U << 0U,
    Binary = 1U << 1U,
};

/// One cell's location within the chunk's byte arena.
///
/// 16 bytes. Deliberately not a QString or QByteArray per cell: a 200 000-row
/// result would then be 200 000 x columns separately allocated, refcounted
/// objects, which is the cost this whole design exists to avoid.
struct Cell {
    std::uint64_t offset = 0;
    std::uint32_t length = 0;
    std::uint32_t flags = 0;
};

/// How a cell should be shown, resolved on demand for visible cells only.
struct CellValue {
    QString text;
    bool isNull = false;
    bool isBinary = false;
    /// The bytes were not valid UTF-8. Rendered with replacement characters and
    /// flagged, rather than silently mangled -- a value that quietly becomes
    /// something else is worse than one that says it could not be decoded.
    bool invalidEncoding = false;
};

/// An immutable block of rows.
///
/// Built on a database I/O thread, sealed, and then handed to the GUI thread as
/// a std::shared_ptr<const ResultChunk>. Exactly one pointer crosses the thread
/// boundary; the row data is never copied a second time.
///
/// The alternative -- one growing result object shared with the UI -- cannot
/// work: it supports either a single immutable delivery at the end, or repeated
/// snapshots that copy the growing vectors, but not incremental display while
/// the producer is still writing. Qt also requires model mutation to happen on
/// the model's own thread. See docs/adr/0006.
class ResultChunk {
public:
    ResultChunk() = default;
    explicit ResultChunk(int columnCount, ResultMemoryReservation reservation = {});

    /// Pre-sizes both vectors so that filling the chunk performs no further
    /// allocation. The budget in docs/07-performance-budgets.md is stated in
    /// terms of this: three allocations per chunk, and no reallocation while
    /// appending.
    void reserve(int rowCount, std::size_t byteEstimate);

    void appendNull();
    void appendValue(const char* data, int length, bool binary);

    [[nodiscard]] int columnCount() const noexcept { return m_columnCount; }
    [[nodiscard]] int rowCount() const noexcept;
    [[nodiscard]] bool isEmpty() const noexcept { return m_cells.empty(); }

    [[nodiscard]] bool isNull(int row, int column) const;

    /// A view into the arena. Valid only for the lifetime of the chunk, which
    /// is why chunks are held by shared_ptr rather than passed around by value.
    [[nodiscard]] QByteArrayView rawValue(int row, int column) const;

    /// Decodes one cell. Called only for cells that are actually visible.
    [[nodiscard]] CellValue value(int row, int column) const;

    /// Bytes of row payload held by this chunk, excluding bookkeeping.
    [[nodiscard]] std::size_t payloadSize() const noexcept { return m_bytes.size(); }

    /// Largest value a single cell may hold. PostgreSQL caps a field at 1 GiB,
    /// so this is unreachable in practice; a value that exceeded it is rejected
    /// explicitly rather than silently truncated by a narrowing conversion.
    static constexpr std::uint64_t kMaxCellLength = 0xFFFFFFFFULL;

private:
    [[nodiscard]] const Cell* cellAt(int row, int column) const;

    // Declared first so the storage is destroyed before its reservation.
    ResultMemoryReservation m_reservation;
    std::vector<std::byte> m_bytes;
    std::vector<Cell> m_cells;
    int m_columnCount = 0;
};

using ResultChunkPtr = std::shared_ptr<const ResultChunk>;

/// How a result ended. Distinct from "did an error occur", because rows already
/// delivered are kept in every case.
enum class ResultState : std::uint8_t {
    Complete,
    /// Rows arrived and then something went wrong. PostgreSQL can and does
    /// deliver rows before a later fatal result; discarding them would throw
    /// away work the user already waited for.
    Partial,
    Cancelled,
    Failed,
};

[[nodiscard]] const char* toString(ResultState state) noexcept;

/// Everything known about an execution once it has finished.
struct CommandSummary {
    ResultState state = ResultState::Complete;
    core::Error error;

    /// The server's command tag, e.g. "SELECT 1204" or "INSERT 0 1".
    QString commandTag;
    /// Rows affected by INSERT/UPDATE/DELETE, or -1 when not applicable.
    long long affectedRows = -1;
    /// Rows actually delivered to the consumer.
    quint64 rowsDelivered = 0;
    bool producedRows = false;

    /// Three separate numbers, because one would hide queueing behind what
    /// looks like server time. See docs/02-interaction-model.md.
    std::chrono::microseconds queueWait{0};
    std::chrono::microseconds execution{0};
    std::chrono::microseconds totalElapsed{0};

    /// True when more than one logical result came back. Counted by terminal
    /// statuses and command tags, never by counting PGresult objects: in
    /// chunked mode one statement legitimately produces many of those.
    bool multipleResults = false;

    /// Where the session stands after this statement, read from the server
    /// rather than inferred from the SQL. A client that decided "that looked
    /// like a COMMIT" would be wrong about `DO` blocks, about errors that
    /// abort a transaction, and about anything it failed to parse.
    TransactionState transactionState = TransactionState::Unknown;
};

} // namespace bazashi::db

Q_DECLARE_METATYPE(bazashi::db::ColumnMeta)
Q_DECLARE_METATYPE(QList<bazashi::db::ColumnMeta>)
Q_DECLARE_METATYPE(bazashi::db::ResultChunkPtr)
Q_DECLARE_METATYPE(bazashi::db::CommandSummary)
