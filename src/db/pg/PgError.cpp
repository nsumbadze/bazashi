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

QString textOrEmpty(const char* value) {
    return value != nullptr ? QString::fromUtf8(value) : QString();
}

/// The technical account, for a details pane and for bug reports.
///
/// libpq's own sentence, plus the phase of the connection it failed in. When
/// nothing recognised the message the summary already *is* that sentence, so
/// repeating it here would only make the dialog say the same thing twice.
QString technicalDetail(const QString& libpqMessage,
                        const ConnectDiagnosis& diagnosis,
                        const QString& whileDoing) {
    if (diagnosis.failure == ConnectFailure::Unknown) {
        return whileDoing;
    }
    if (whileDoing.isEmpty()) {
        return libpqMessage;
    }
    return QStringLiteral("%1 (%2)").arg(libpqMessage, whileDoing);
}

} // namespace

ConnectTarget targetFromConnection(PGconn* conn) {
    ConnectTarget target;
    if (conn == nullptr) {
        return target;
    }

    target.host = textOrEmpty(PQhost(conn));
    target.user = textOrEmpty(PQuser(conn));
    target.database = textOrEmpty(PQdb(conn));
    target.port = textOrEmpty(PQport(conn)).toInt();
    return target;
}

core::Error errorFromConnection(PGconn* conn, const QString& whileDoing) {
    const QString libpqMessage = tidyLibpqMessage(conn != nullptr ? PQerrorMessage(conn) : nullptr);
    const ConnectDiagnosis diagnosis =
        diagnoseConnectFailure(libpqMessage, targetFromConnection(conn));

    // No SQLSTATE is set here on purpose. A connection that never reached a
    // backend has no SQLSTATE, and manufacturing one would make the status
    // strip claim a precision the failure does not have.
    return core::Error(core::ErrorKind::Connection, diagnosis.summary)
        .withDetail(technicalDetail(libpqMessage, diagnosis, whileDoing))
        .withNextAction(diagnosis.nextAction);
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
