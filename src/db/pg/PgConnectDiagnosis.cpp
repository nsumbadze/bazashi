// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgConnectDiagnosis.h"

#include <utility>

namespace bazashi::db::pg {
namespace {

bool has(const QString& message, const char* fragment) {
    return message.contains(QLatin1String(fragment), Qt::CaseInsensitive);
}

/// "127.0.0.1:5432", or just the host when libpq reported no port.
QString targetLabel(const ConnectTarget& target) {
    QString host = target.host.isEmpty() ? QStringLiteral("the server") : target.host;
    if (target.port <= 0) {
        return host;
    }
    return QStringLiteral("%1:%2").arg(host, QString::number(target.port));
}

/// `user "bob"`, or `the user` when libpq did not tell us which.
///
/// The word is part of the label rather than the sentence so that both forms
/// read as English. A sentence written around a name and then handed an empty
/// string is how "rejected the password for user """ reaches a screen.
QString labelled(const char* noun, const QString& value) {
    if (value.isEmpty()) {
        return QStringLiteral("the %1").arg(QLatin1String(noun));
    }
    return QStringLiteral("%1 \"%2\"").arg(QLatin1String(noun), value);
}

/// True when the refused attempt was unencrypted.
///
/// PostgreSQL ends the pg_hba refusal with how the connection presented
/// itself: "no encryption" since 12, "SSL off" before that. A server that only
/// has `hostssl` lines for this address refuses an unencrypted attempt with
/// exactly the same wording as one that has no line at all, so this is the
/// difference between "ask an administrator" and "turn on TLS".
bool refusedWhileUnencrypted(const QString& message) {
    return has(message, "no encryption") || has(message, "SSL off");
}

/// Names the three fields once, so that nineteen call sites do not have to.
ConnectDiagnosis diagnosed(ConnectFailure failure, QString summary, QString nextAction) {
    return {.failure = failure, .summary = std::move(summary), .nextAction = std::move(nextAction)};
}

} // namespace

const char* toString(ConnectFailure failure) noexcept {
    switch (failure) {
    case ConnectFailure::Unknown:
        return "unknown";
    case ConnectFailure::HostNotFound:
        return "host-not-found";
    case ConnectFailure::ConnectionRefused:
        return "connection-refused";
    case ConnectFailure::NetworkUnreachable:
        return "network-unreachable";
    case ConnectFailure::TimedOut:
        return "timed-out";
    case ConnectFailure::HostNotAllowed:
        return "host-not-allowed";
    case ConnectFailure::PasswordRejected:
        return "password-rejected";
    case ConnectFailure::PasswordRequired:
        return "password-required";
    case ConnectFailure::RoleNotFound:
        return "role-not-found";
    case ConnectFailure::DatabaseNotFound:
        return "database-not-found";
    case ConnectFailure::DatabaseNotAcceptingConnections:
        return "database-not-accepting-connections";
    case ConnectFailure::PermissionDenied:
        return "permission-denied";
    case ConnectFailure::TooManyConnections:
        return "too-many-connections";
    case ConnectFailure::ServerStarting:
        return "server-starting";
    case ConnectFailure::ServerShuttingDown:
        return "server-shutting-down";
    case ConnectFailure::TlsNotSupportedByServer:
        return "tls-not-supported-by-server";
    case ConnectFailure::TlsVerificationFailed:
        return "tls-verification-failed";
    case ConnectFailure::AuthMethodUnsupported:
        return "auth-method-unsupported";
    case ConnectFailure::CleartextPasswordRefused:
        return "cleartext-password-refused";
    case ConnectFailure::ConnectionClosedEarly:
        return "connection-closed-early";
    }
    return "unknown";
}

ConnectFailure classifyConnectFailure(const QString& libpqMessage) {
    if (libpqMessage.isEmpty()) {
        return ConnectFailure::Unknown;
    }

    // Messages the *backend* produced come first. They are the unambiguous
    // ones: the server reached a decision and said why, so nothing below can
    // describe the failure better.

    // Both wordings mean the same thing to the user -- this address is not
    // allowed in -- and neither has anything to do with the password.
    if (has(libpqMessage, "no pg_hba.conf entry") ||
        has(libpqMessage, "pg_hba.conf rejects connection")) {
        return ConnectFailure::HostNotAllowed;
    }
    if (has(libpqMessage, "password authentication failed")) {
        return ConnectFailure::PasswordRejected;
    }
    if (has(libpqMessage, "no password supplied") || has(libpqMessage, "requires a password")) {
        return ConnectFailure::PasswordRequired;
    }
    if (has(libpqMessage, "role \"") && has(libpqMessage, "does not exist")) {
        return ConnectFailure::RoleNotFound;
    }
    if (has(libpqMessage, "database \"") && has(libpqMessage, "does not exist")) {
        return ConnectFailure::DatabaseNotFound;
    }
    if (has(libpqMessage, "is not currently accepting connections")) {
        return ConnectFailure::DatabaseNotAcceptingConnections;
    }
    if (has(libpqMessage, "permission denied for database")) {
        return ConnectFailure::PermissionDenied;
    }
    if (has(libpqMessage, "too many clients already") ||
        has(libpqMessage, "remaining connection slots") ||
        has(libpqMessage, "connection limit exceeded") ||
        has(libpqMessage, "too many connections for role")) {
        return ConnectFailure::TooManyConnections;
    }
    if (has(libpqMessage, "the database system is shutting down")) {
        return ConnectFailure::ServerShuttingDown;
    }
    if (has(libpqMessage, "the database system is starting up") ||
        has(libpqMessage, "the database system is in recovery mode") ||
        has(libpqMessage, "not yet accepting connections")) {
        return ConnectFailure::ServerStarting;
    }

    // Then TLS, which fails before any of the above could be reported.

    if (has(libpqMessage, "server does not support SSL")) {
        return ConnectFailure::TlsNotSupportedByServer;
    }
    // "SSL SYSCALL error: EOF detected" is a socket that went away mid-TLS, not
    // a certificate the client refused. Classifying it with the certificate
    // failures would send the user to check a CA that was never the problem.
    if (has(libpqMessage, "SSL SYSCALL")) {
        return ConnectFailure::ConnectionClosedEarly;
    }
    if (has(libpqMessage, "certificate") || has(libpqMessage, "SSL error") ||
        has(libpqMessage, "does not match host name")) {
        return ConnectFailure::TlsVerificationFailed;
    }
    if (has(libpqMessage, "server requested a cleartext password")) {
        return ConnectFailure::CleartextPasswordRefused;
    }
    if (has(libpqMessage, "authentication method") || has(libpqMessage, "channel binding") ||
        has(libpqMessage, "SASL") || has(libpqMessage, "GSSAPI") || has(libpqMessage, "SSPI") ||
        has(libpqMessage, "Kerberos")) {
        return ConnectFailure::AuthMethodUnsupported;
    }

    // Finally the socket itself, including our own connect deadline.

    if (has(libpqMessage, "could not translate host name") ||
        has(libpqMessage, "Name or service not known") ||
        has(libpqMessage, "Temporary failure in name resolution") ||
        has(libpqMessage, "nodename nor servname") ||
        has(libpqMessage, "No address associated with hostname")) {
        return ConnectFailure::HostNotFound;
    }
    if (has(libpqMessage, "Connection refused")) {
        return ConnectFailure::ConnectionRefused;
    }
    if (has(libpqMessage, "Network is unreachable") || has(libpqMessage, "No route to host") ||
        has(libpqMessage, "Host is unreachable")) {
        return ConnectFailure::NetworkUnreachable;
    }
    if (has(libpqMessage, "timed out") || has(libpqMessage, "timeout expired")) {
        return ConnectFailure::TimedOut;
    }
    if (has(libpqMessage, "server closed the connection unexpectedly") ||
        has(libpqMessage, "Connection reset by peer")) {
        return ConnectFailure::ConnectionClosedEarly;
    }

    return ConnectFailure::Unknown;
}

ConnectDiagnosis diagnoseConnectFailure(const QString& libpqMessage, const ConnectTarget& target) {
    const ConnectFailure failure = classifyConnectFailure(libpqMessage);
    const QString where = targetLabel(target);
    const QString user = labelled("user", target.user);
    const QString database = labelled("database", target.database);

    switch (failure) {
    case ConnectFailure::HostNotFound:
        return diagnosed(
            failure,
            QStringLiteral("The host name \"%1\" did not resolve to an address.").arg(target.host),
            QStringLiteral("Check it for typos, or use an IP address. A name that only "
                           "exists inside a VPN or a container network needs that "
                           "network to be up first."));

    case ConnectFailure::ConnectionRefused:
        return diagnosed(
            failure,
            QStringLiteral("Nothing is listening on %1.").arg(where),
            QStringLiteral("The address answered, so the machine is up and the port is "
                           "wrong or the server is not running. Check the port, and "
                           "start the server if it is stopped."));

    case ConnectFailure::NetworkUnreachable:
        return diagnosed(
            failure,
            QStringLiteral("%1 could not be reached from this machine.").arg(where),
            QStringLiteral("Check the route, the VPN, or whether the address is private "
                           "to a network this machine is not on. A firewall that drops "
                           "packets instead of refusing them looks like a timeout, not "
                           "like this."));

    case ConnectFailure::TimedOut:
        return diagnosed(
            failure,
            QStringLiteral("%1 did not answer before the connection timed out.").arg(where),
            QStringLiteral("Check that the address and port are right and that the "
                           "server is running. A firewall that drops packets rather than "
                           "refusing them looks exactly like this, and usually needs an "
                           "SSH tunnel."));

    case ConnectFailure::HostNotAllowed: {
        QString action =
            QStringLiteral("This is a server-side access rule, not a wrong password: the "
                           "server will not accept this address for %1 on %2 at all. An "
                           "administrator has to add a matching pg_hba.conf line and reload "
                           "the server.")
                .arg(user, database);
        if (refusedWhileUnencrypted(libpqMessage)) {
            // A server whose rule for this address is `hostssl` refuses an
            // unencrypted attempt with the same sentence as one that has no
            // rule at all, and that one the user can fix themselves.
            action += QStringLiteral(" The attempt was unencrypted, so a server that only "
                                     "allows TLS from here would also refuse it this way: "
                                     "try SSL mode \"require\" first.");
        }
        return diagnosed(
            failure,
            QStringLiteral("%1 refused the connection: its pg_hba.conf does not allow %2 "
                           "to reach %3 from this address.")
                .arg(where, user, database),
            action);
    }

    case ConnectFailure::PasswordRejected:
        return diagnosed(
            failure,
            QStringLiteral("%1 rejected the password for %2.").arg(where, user),
            QStringLiteral("Check the password -- and the user name: when a server uses "
                           "password authentication it reports a user that does not "
                           "exist with this same message. If the password is stored in "
                           "your keyring, re-enter it to replace the stored value."));

    case ConnectFailure::PasswordRequired:
        return diagnosed(
            failure,
            QStringLiteral("%1 asked %2 for a password and none was supplied.").arg(where, user),
            QStringLiteral("Enter a password for this connection, or add a matching line "
                           "to ~/.pgpass."));

    case ConnectFailure::RoleNotFound:
        return diagnosed(
            failure,
            QStringLiteral("%1 has no role named \"%2\".").arg(where, target.user),
            QStringLiteral("Check the user name for typos, and that this is the server "
                           "the role was created on. Roles are per-cluster: one that "
                           "exists on another server is a different role."));

    case ConnectFailure::DatabaseNotFound:
        return diagnosed(
            failure,
            QStringLiteral("%1 has no database named \"%2\".").arg(where, target.database),
            QStringLiteral("Check the name for typos. Connecting to \"postgres\" and "
                           "running SELECT datname FROM pg_database will show what is "
                           "actually there."));

    case ConnectFailure::DatabaseNotAcceptingConnections:
        return diagnosed(
            failure,
            QStringLiteral("%1 on %2 is not accepting connections.").arg(database, where),
            QStringLiteral("It is a template database, or it was closed with ALLOW_"
                           "CONNECTIONS false. An administrator can reopen it with "
                           "ALTER DATABASE ... WITH ALLOW_CONNECTIONS true."));

    case ConnectFailure::PermissionDenied:
        return diagnosed(
            failure,
            QStringLiteral("%1 is not allowed to connect to %2.").arg(user, database),
            QStringLiteral("The role exists and its password was accepted; what it "
                           "lacks is CONNECT on this database. Ask for GRANT CONNECT to "
                           "be granted, or connect to a database it can reach."));

    case ConnectFailure::TooManyConnections:
        return diagnosed(
            failure,
            QStringLiteral("%1 has no connection slots left.").arg(where),
            QStringLiteral("Wait for a connection to be released, close sessions this "
                           "machine is holding, or ask for max_connections to be raised. "
                           "A connection pooler in front of the server is the usual fix."));

    case ConnectFailure::ServerStarting:
        return diagnosed(
            failure,
            QStringLiteral("%1 is still starting up.").arg(where),
            QStringLiteral("Wait a moment and connect again. A server replaying its log "
                           "after an unclean shutdown can take a while to open."));

    case ConnectFailure::ServerShuttingDown:
        return diagnosed(failure,
                         QStringLiteral("%1 is shutting down.").arg(where),
                         QStringLiteral("Wait for it to come back, then connect again."));

    case ConnectFailure::TlsNotSupportedByServer:
        return diagnosed(
            failure,
            QStringLiteral("%1 does not offer TLS, and this connection requires it.").arg(where),
            QStringLiteral("Turn TLS on at the server, or lower this connection's SSL "
                           "mode -- but not for a server off this machine: without TLS "
                           "the password and every row cross the network in the clear."));

    case ConnectFailure::TlsVerificationFailed:
        return diagnosed(
            failure,
            QStringLiteral("TLS failed: the certificate offered by %1 was not accepted.")
                .arg(where),
            QStringLiteral("Check that the certificate names this host and is signed by "
                           "a CA this machine trusts, and that the root certificate is "
                           "configured. Dropping to SSL mode \"require\" would silence "
                           "this by no longer checking who answered."));

    case ConnectFailure::AuthMethodUnsupported:
        return diagnosed(
            failure,
            QStringLiteral("%1 asked for an authentication method this client cannot use.")
                .arg(where),
            QStringLiteral("Check which method pg_hba.conf selects for this address. "
                           "SCRAM needs PostgreSQL 10 or newer at both ends; GSSAPI and "
                           "SSPI need a Kerberos ticket this process can see."));

    case ConnectFailure::CleartextPasswordRefused:
        return diagnosed(
            failure,
            QStringLiteral("%1 asked for the password in cleartext, and it was not sent.")
                .arg(where),
            QStringLiteral("Change the method for this address in pg_hba.conf from "
                           "\"password\" to \"scram-sha-256\". LDAP, PAM and RADIUS ask "
                           "the same way and are refused too. If the server never asked "
                           "for this before, find out who is answering."));

    case ConnectFailure::ConnectionClosedEarly:
        return diagnosed(
            failure,
            QStringLiteral("%1 closed the connection before answering.").arg(where),
            QStringLiteral("Usually the port belongs to something that is not "
                           "PostgreSQL, or a proxy in between dropped the connection. "
                           "Check the port, then the server log -- the server records a "
                           "reason it did not send."));

    case ConnectFailure::Unknown:
        break;
    }

    // Nothing recognised it. The libpq text becomes the summary rather than
    // being replaced by a vaguer sentence of our own: an unrecognised message
    // is still the only true account of what happened. The fallback is for the
    // one case where there is no account at all.
    return diagnosed(
        ConnectFailure::Unknown,
        libpqMessage.isEmpty()
            ? QStringLiteral("The connection to %1 failed, and libpq reported no reason.")
                  .arg(where)
            : libpqMessage,
        QStringLiteral("Check the host, port, database and credentials for %1, and the "
                       "server log for the line matching this attempt.")
            .arg(where));
}

} // namespace bazashi::db::pg
