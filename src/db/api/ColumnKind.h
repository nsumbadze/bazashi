// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace bazashi::db {

/// What a column holds, as coarsely as a user interface needs to know.
///
/// The server sorts by the column's real type either way; the only thing this
/// decides is what the menu *calls* the two directions. "A → Z" over a column
/// of integers is a menu describing something other than what the click does,
/// and "Lowest first" over a column of surnames is the same mistake the other
/// way round.
enum class ColumnKind : std::uint8_t { Text, Number, Temporal, Boolean, Other };

/// Classifies a `ColumnMeta::typeOid`.
///
/// The numbers are PostgreSQL's built-in type OIDs. They are fixed by the
/// catalog, identical on every server and every version, and already part of
/// the wire protocol this struct came off -- which is why they can be written
/// here instead of costing a catalog query per result. An OID this does not
/// know (a domain, an enum, an extension type) is `Other`, which is described
/// in neutral words rather than guessed at.
[[nodiscard]] ColumnKind columnKind(unsigned int typeOid) noexcept;

} // namespace bazashi::db
