// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include <cstdint>

namespace bazashi::db::pg {

/// Why a connection attempt did not produce a usable session.
///
/// libpq hands back one string and no code: a connection that never reached a
/// backend has no SQLSTATE, and one that did reach a backend still arrives as
/// `PQerrorMessage` text rather than as a `PGresult`. "Could not connect" plus
/// that string is technically complete and practically useless -- the user has
/// to know that `no pg_hba.conf entry` means their address is not allowed, and
/// that `password authentication failed` is also what a misspelled user name
/// looks like.
///
/// So the string is classified once, here, and everything downstream reasons
/// about the cause instead of re-matching substrings. The raw text is never
/// discarded; it travels on as the Error's detail.
enum class ConnectFailure : std::uint8_t {
    /// Not recognised. The libpq text is all there is, and it is shown as-is.
    Unknown,
    /// The host name did not resolve.
    HostNotFound,
    /// The address answered, and nothing is listening on the port.
    ConnectionRefused,
    /// The network stack could not reach the address at all.
    NetworkUnreachable,
    /// No answer before the deadline.
    TimedOut,
    /// The server is listening and `pg_hba.conf` has no line for this
    /// address/user/database combination, or has one that rejects it. This is
    /// the "my IP is blocked" failure.
    HostNotAllowed,
    /// The server asked for a password and refused the one it got. Also what a
    /// nonexistent user name looks like under password authentication.
    PasswordRejected,
    /// The server asked for a password and the client had none to send.
    PasswordRequired,
    /// The server said the role does not exist.
    RoleNotFound,
    /// The server said the database does not exist.
    DatabaseNotFound,
    /// The database exists and is closed to connections.
    DatabaseNotAcceptingConnections,
    /// The role exists and lacks CONNECT on the database.
    PermissionDenied,
    /// The server is at its connection limit.
    TooManyConnections,
    /// The server is still starting, or is recovering.
    ServerStarting,
    /// The server is shutting down.
    ServerShuttingDown,
    /// The server declined TLS and this connection required it.
    TlsNotSupportedByServer,
    /// TLS was negotiated and the server's certificate was not accepted.
    TlsVerificationFailed,
    /// The server asked for an authentication method this client cannot do.
    AuthMethodUnsupported,
    /// The server asked for the password itself, and was refused it.
    CleartextPasswordRefused,
    /// The socket closed mid-handshake, with no explanation from the server.
    ConnectionClosedEarly,
};

[[nodiscard]] const char* toString(ConnectFailure failure) noexcept;

/// What the client knows about the attempt, for naming things in the summary.
///
/// Read back from the connection rather than from the saved configuration, so
/// that what the message names is what libpq actually tried. Holds no
/// password, and nothing here is ever written anywhere: see ADR-0004.
struct ConnectTarget {
    QString host;
    int port = 0;
    QString user;
    QString database;
};

/// A connection failure in words, with the cause kept alongside so that callers
/// can branch on it without parsing prose.
struct ConnectDiagnosis {
    ConnectFailure failure = ConnectFailure::Unknown;
    /// One sentence naming the cause, in our words, not libpq's. Never empty.
    QString summary;
    /// What to try. Never empty -- product principle 7.
    QString nextAction;
};

/// Classifies a libpq connection-failure message.
///
/// Matching is on the fragments PostgreSQL and libpq have used for many major
/// versions, and it is deliberately one-way: an unrecognised message becomes
/// `Unknown`, never a confident guess. A wrong diagnosis is worse than none,
/// because the user acts on it.
[[nodiscard]] ConnectFailure classifyConnectFailure(const QString& libpqMessage);

/// Classifies, then says what happened and what to do about it.
[[nodiscard]] ConnectDiagnosis diagnoseConnectFailure(const QString& libpqMessage,
                                                      const ConnectTarget& target);

} // namespace bazashi::db::pg
