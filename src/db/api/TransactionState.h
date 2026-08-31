// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include <cstdint>

namespace bazashi::db {

/// Whether a session is inside a transaction, and whether that transaction is
/// still usable.
///
/// This is a property of the *session*, not of a tab. A connection's query
/// session is shared between its tabs, so a transaction one tab opens is one
/// every other tab on that connection is inside. That is inherent to sharing a
/// session and is why the state is reported everywhere the connection appears
/// rather than being tracked per editor.
enum class TransactionState : std::uint8_t {
    /// No transaction. Every statement commits on its own.
    Idle,
    /// Inside a transaction. Nothing is durable until COMMIT.
    Active,
    /// Inside a transaction that has failed. PostgreSQL rejects everything but
    /// ROLLBACK with 25P02 until it is ended -- a distinct state because
    /// "commit" is not an option from here, and offering it would be a lie.
    Failed,
    /// The session is not in a position to say: still connecting, or gone.
    Unknown,
};

[[nodiscard]] const char* toString(TransactionState state) noexcept;

/// True while something is open that a COMMIT or ROLLBACK would end.
[[nodiscard]] constexpr bool isInTransaction(TransactionState state) noexcept {
    return state == TransactionState::Active || state == TransactionState::Failed;
}

} // namespace bazashi::db
