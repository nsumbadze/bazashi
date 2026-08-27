// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/pg/PgError.h"

namespace bazashi::db::pg {
namespace {

QString fieldOrEmpty(const PGresult* result, int fieldCode) {
    // PQresultErrorField takes a non-const PGresult* in libpq's signature even
    // though it does not modify it. The cast is confined to this one place.
    const char* value = PQresultErrorField(const_cast<PGresult*>(result), fieldCode);
    return value != nullptr ? QString::fromUtf8(value) : QString();
}

/// libpq appends a newline to its error messages. Leaving it in produces status
/// strips with a blank second line.
QString tidyLibpqMessage(const char* raw) {
    if (raw == nullptr) {
        return QStringLiteral("Unknown libpq error.");
    }
    QString message = QString::fromUtf8(raw).trimmed();
    return message.isEmpty() ? QStringLiteral("Unknown libpq error.") : message;
}

} // namespace

QString suggestConnectionNextAction(const QString& libpqMessage, const QString& host, int port) {
    const QString target = QStringLiteral("%1:%2").arg(host, QString::number(port));

    if (libpqMessage.contains(QLatin1String("Connection refused"), Qt::CaseInsensitive)) {
        return QStringLiteral("Nothing is listening on %1. Check the port, or start the server "
                              "(for a Docker Compose stack: docker compose up -d).")
            .arg(target);
    }
    if (libpqMessage.contains(QLatin1String("could not translate host name"),
                              Qt::CaseInsensitive) ||
        libpqMessage.contains(QLatin1String("Name or service not known"), Qt::CaseInsensitive)) {
        return QStringLiteral("The host name \"%1\" did not resolve. Check it for typos, "
                              "or use an IP address.")
            .arg(host);
    }
    if (libpqMessage.contains(QLatin1String("password authentication failed"),
                              Qt::CaseInsensitive)) {
        return QStringLiteral("Check the user name and password. If the password is stored "
                              "in your keyring, re-enter it to replace the stored value.");
    }
    if (libpqMessage.contains(QLatin1String("no password supplied"), Qt::CaseInsensitive)) {
        return QStringLiteral("This server requires a password. Enter one, or add an entry "
                              "to ~/.pgpass.");
    }
    if (libpqMessage.contains(QLatin1String("does not exist"), Qt::CaseInsensitive)) {
        return QStringLiteral("Check the database and user names; the server rejected one "
                              "of them as unknown.");
    }
    if (libpqMessage.contains(QLatin1String("SSL"), Qt::CaseSensitive) ||
        libpqMessage.contains(QLatin1String("certificate"), Qt::CaseInsensitive)) {
        return QStringLiteral("TLS negotiation failed. Try a different SSL mode, or check "
                              "the server certificate.");
    }
    if (libpqMessage.contains(QLatin1String("timeout"), Qt::CaseInsensitive) ||
        libpqMessage.contains(QLatin1String("timed out"), Qt::CaseInsensitive)) {
        return QStringLiteral("The server at %1 did not answer in time. It may be behind a "
                              "firewall, or an SSH tunnel may be needed.")
            .arg(target);
    }
    return QStringLiteral("Check the host, port, database and credentials for %1.").arg(target);
}

core::Error errorFromConnection(PGconn* conn, const QString& whileDoing) {
    const QString message = tidyLibpqMessage(conn != nullptr ? PQerrorMessage(conn) : nullptr);

    QString host;
    int port = 0;
    if (conn != nullptr) {
        const char* hostValue = PQhost(conn);
        const char* portValue = PQport(conn);
        host = hostValue != nullptr ? QString::fromUtf8(hostValue) : QString();
        port = portValue != nullptr ? QString::fromUtf8(portValue).toInt() : 0;
    }

    // No SQLSTATE is set here on purpose. A connection that never reached a
    // backend has no SQLSTATE, and manufacturing one would make the status
    // strip claim a precision the failure does not have.
    return core::Error(core::ErrorKind::Connection, message)
        .withDetail(whileDoing)
        .withNextAction(suggestConnectionNextAction(message, host, port));
}

core::Error errorFromResult(const PGresult* result, const core::QuerySourceSpan* span) {
    if (result == nullptr) {
        return core::Error(core::ErrorKind::Protocol,
                           QStringLiteral("The server returned no result."))
            .withNextAction(QStringLiteral("Reconnect and try again."));
    }

    const QString sqlState = fieldOrEmpty(result, PG_DIAG_SQLSTATE);
    const QString primary = fieldOrEmpty(result, PG_DIAG_MESSAGE_PRIMARY);

    const QString message =
        primary.isEmpty() ? tidyLibpqMessage(PQresultErrorMessage(result)) : primary;

    if (sqlState == QLatin1String(sqlstate::kQueryCanceled)) {
        return core::Error(core::ErrorKind::Cancelled, QStringLiteral("Query cancelled."))
            .withSqlState(sqlState);
    }

    core::Error error = core::Error(core::ErrorKind::Server, message)
                            .withSqlState(sqlState)
                            .withDetail(fieldOrEmpty(result, PG_DIAG_MESSAGE_DETAIL))
                            .withHint(fieldOrEmpty(result, PG_DIAG_MESSAGE_HINT));

    if (span != nullptr) {
        // PG_DIAG_STATEMENT_POSITION is absent for most errors and is "0" for
        // errors with no position at all; locationFromPgPosition treats both as
        // "no caret" rather than pointing at the first character.
        const QString position = fieldOrEmpty(result, PG_DIAG_STATEMENT_POSITION);
        if (!position.isEmpty()) {
            if (const auto location = span->locationFromPgPosition(position.toInt())) {
                error = std::move(error).withLocation(*location);
            }
        }
    }

    if (sqlState == QLatin1String(sqlstate::kReadOnlySqlTransaction)) {
        return std::move(error).withNextAction(
            QStringLiteral("This connection is read-only. Open a writable connection to "
                           "make changes, or clear read-only in the connection settings."));
    }

    return error;
}

bool isQueryCanceled(const PGresult* result) {
    return result != nullptr &&
           fieldOrEmpty(result, PG_DIAG_SQLSTATE) == QLatin1String(sqlstate::kQueryCanceled);
}

} // namespace bazashi::db::pg
