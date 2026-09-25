// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <libpq-fe.h>

#include "core/Error.h"
#include "core/QuerySourceSpan.h"
#include "db/pg/PgConnectDiagnosis.h"

namespace bazashi::db::pg {

/// SQLSTATE values this project reasons about by name rather than by string
/// literal scattered through the code.
namespace sqlstate {
inline constexpr const char* kQueryCanceled = "57014"; ///< The server confirmed a cancel.
inline constexpr const char* kReadOnlySqlTransaction = "25006";
inline constexpr const char* kAdminShutdown = "57P01";
inline constexpr const char* kConnectionFailure = "08006";
} // namespace sqlstate

/// What libpq will say about `conn`: the host, port, user and database it
/// actually tried, read back from the connection rather than from the saved
/// configuration. An empty field means libpq had none, not that the caller
/// should substitute its own guess.
[[nodiscard]] ConnectTarget targetFromConnection(PGconn* conn);

/// Builds an Error from a failed connection.
///
/// Connection failures usually carry no SQLSTATE at all: DNS resolution,
/// refused sockets and TLS setup never reach a PostgreSQL backend to produce
/// one. The Error therefore leaves sqlState empty rather than inventing a code,
/// and the UI is written to expect that.
///
/// The message the user sees is the diagnosis -- which of the twenty ways a
/// connection fails this was, named in our words. libpq's own sentence is not
/// thrown away: it becomes the Error's detail, so a bug report and a
/// `\connect` at a terminal still agree about what the server said.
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

} // namespace bazashi::db::pg
