// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <libpq-fe.h>

#include "core/Error.h"
#include "core/QuerySourceSpan.h"

namespace bazashi::db::pg {

/// SQLSTATE values this project reasons about by name rather than by string
/// literal scattered through the code.
namespace sqlstate {
inline constexpr const char* kQueryCanceled = "57014"; ///< The server confirmed a cancel.
inline constexpr const char* kReadOnlySqlTransaction = "25006";
inline constexpr const char* kAdminShutdown = "57P01";
inline constexpr const char* kConnectionFailure = "08006";
} // namespace sqlstate

/// Builds an Error from a failed connection.
///
/// Connection failures usually carry no SQLSTATE at all: DNS resolution,
/// refused sockets and TLS setup never reach a PostgreSQL backend to produce
/// one. The Error therefore leaves sqlState empty rather than inventing a code,
/// and the UI is written to expect that.
[[nodiscard]] core::Error errorFromConnection(PGconn* conn, const QString& whileDoing);

/// Builds an Error from a failed PGresult, carrying SQLSTATE, detail and hint.
///
/// When a span is supplied, PG_DIAG_STATEMENT_POSITION is converted into editor
/// coordinates. That conversion is not a cast: PostgreSQL's position is 1-based
/// and counted in characters relative to the statement it was sent, while a Qt
/// editor addresses UTF-16 code units relative to the whole buffer.
[[nodiscard]] core::Error errorFromResult(const PGresult* result,
                                          const core::QuerySourceSpan* span = nullptr);

/// True when a result's SQLSTATE says the server cancelled the query, which is
/// the only evidence that a cancel request actually took effect.
[[nodiscard]] bool isQueryCanceled(const PGresult* result);

/// Suggests what the user should try next for a connection-level failure.
/// Derived from the libpq message, because that is the only information there
/// is when no SQLSTATE was produced.
[[nodiscard]] QString
suggestConnectionNextAction(const QString& libpqMessage, const QString& host, int port);

} // namespace bazashi::db::pg
