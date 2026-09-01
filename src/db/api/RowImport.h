// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

#include "db/api/TableQuery.h"

namespace bazashi::db {

/// One row of values to insert, positionally matching ImportTarget::columns.
///
/// `std::nullopt` is SQL NULL, and stays distinct from the empty string every
/// step of the way -- an import that turns one into the other writes a value
/// nobody chose, and nothing afterwards can tell which rows it happened to.
using ImportRow = QList<std::optional<QString>>;

/// Where the rows go and which columns they fill.
struct ImportTarget {
    QString schema;
    QString relation;
    /// Target column names, in the order the values arrive.
    QStringList columns;
};

/// Why a batch cannot be turned into an INSERT.
///
/// Refusing is the feature, as it is for edits: an INSERT built from a
/// mismatched row writes the wrong value into the wrong column, and it looks
/// exactly like a successful import until somebody reads the table.
enum class ImportRefusal : std::uint8_t {
    None,
    /// No schema or no relation.
    NoTarget,
    /// No column was mapped, so there is nothing to write.
    NoColumns,
    /// The same target column was mapped twice. PostgreSQL would reject it,
    /// but late and with a message about the table rather than the mapping.
    DuplicateColumn,
    /// A row has a different number of values than there are columns.
    RowLengthMismatch,
    /// The batch needs more bound parameters than the protocol carries.
    /// Callers size batches with rowsPerBatch(), so this is a bug, not input.
    TooManyParameters,
};

[[nodiscard]] const char* toString(ImportRefusal refusal) noexcept;

/// The statement for one batch, or the reason there is none.
struct ImportPlan {
    ImportRefusal refusal = ImportRefusal::None;
    BoundStatement statement;
    /// How many rows the statement must report having inserted.
    int expectedRows = 0;

    [[nodiscard]] bool isUsable() const { return refusal == ImportRefusal::None; }
};

/// Supplies rows to an import, a batch at a time.
///
/// A pull interface rather than a list, because the file being imported is
/// exactly the file too big to hold in memory twice. The importer asks for as
/// many rows as one statement can carry, sends them, and asks again -- so a
/// two-gigabyte file costs one batch of memory, not two gigabytes.
class ImportSource {
public:
    ImportSource() = default;
    ImportSource(const ImportSource&) = delete;
    ImportSource& operator=(const ImportSource&) = delete;
    ImportSource(ImportSource&&) = delete;
    ImportSource& operator=(ImportSource&&) = delete;
    virtual ~ImportSource() = default;

    /// Fills `rows` with at most `max` rows. Returns false on error; an empty
    /// `rows` with a true return is the end of the input.
    [[nodiscard]] virtual bool nextBatch(int max, QList<ImportRow>& rows) = 0;

    /// Why nextBatch() returned false, phrased for the user and naming a line.
    [[nodiscard]] virtual QString error() const = 0;
};

/// The most bound parameters one extended-protocol message can carry.
///
/// A 16-bit count in the wire protocol, so this is a hard ceiling rather than
/// a tuning choice: exceed it and the server rejects the whole statement.
inline constexpr int kMaxBoundParameters = 65535;

/// How many rows to put in one INSERT, given the column count.
///
/// Never zero for a sane column count, and never so many that the batch cannot
/// be sent. A caller that picked its own number would work on a five-column
/// table and fail on a wide one.
[[nodiscard]] int rowsPerBatch(int columns, int requested);

} // namespace bazashi::db
