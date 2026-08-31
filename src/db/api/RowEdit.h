// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>

#include <cstdint>
#include <optional>

#include "db/api/TableQuery.h"

namespace bazashi::db {

/// A value the user typed into a cell, or NULL.
///
/// `std::nullopt` is SQL NULL and an empty string is the empty string. Every
/// layer here keeps them apart, because a client that conflates them will
/// eventually write one where the user meant the other and there is no way to
/// tell afterwards.
struct CellValueEdit {
    QString column;
    std::optional<QString> value;
};

enum class RowChangeKind : std::uint8_t { Update, Insert, Delete };

/// One row's worth of pending change.
struct RowChange {
    RowChangeKind kind = RowChangeKind::Update;

    /// How the row is found: primary-key column to the value it had **when it
    /// was read**, not the value being written. Empty for an insert.
    QList<CellValueEdit> identity;

    /// What to write. Empty for a delete.
    QList<CellValueEdit> values;
};

/// Everything queued against one relation.
struct ChangeSet {
    QString schema;
    QString relation;
    QList<RowChange> changes;

    [[nodiscard]] bool isEmpty() const { return changes.isEmpty(); }
};

/// Why a change set cannot be turned into SQL.
///
/// Refusing is the feature. An UPDATE that cannot name exactly one row is an
/// UPDATE that changes rows the user never looked at, and there is no undo.
enum class EditRefusal : std::uint8_t {
    None,
    /// The relation has no primary key, so no row can be addressed uniquely.
    NoPrimaryKey,
    /// A change carries no identity, which would produce an unqualified
    /// UPDATE or DELETE -- the statement that empties a table.
    UnidentifiedRow,
    /// An update with nothing to set, or an insert with no values.
    NothingToWrite,
    /// No schema or no relation.
    NoTarget,
};

[[nodiscard]] const char* toString(EditRefusal refusal) noexcept;

/// The statements for a change set, or the reason there are none.
struct EditPlan {
    EditRefusal refusal = EditRefusal::None;
    QList<BoundStatement> statements;

    /// How many rows each statement must affect for the set to be committed.
    /// Always 1 today; carried explicitly so the check reads as a decision
    /// rather than a magic number at the call site.
    int expectedRowsPerStatement = 1;

    [[nodiscard]] bool isUsable() const { return refusal == EditRefusal::None; }
};

} // namespace bazashi::db
