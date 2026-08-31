// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Sqlite.h"

#include <sqlite3.h>

namespace bazashi::app::sqlite {

void DatabaseDeleter::operator()(sqlite3* handle) const noexcept {
    // sqlite3_close_v2 rather than sqlite3_close: it succeeds even when
    // statements are still outstanding, deferring the close instead of leaking
    // the handle. During teardown that difference matters.
    sqlite3_close_v2(handle);
}

void StatementDeleter::operator()(sqlite3_stmt* handle) const noexcept {
    sqlite3_finalize(handle);
}

Statement::Statement(sqlite3* database, const QString& sql)
    : m_database(database) {
    const QByteArray utf8 = sql.toUtf8();
    sqlite3_stmt* raw = nullptr;
    const int rc = sqlite3_prepare_v2(
        database, utf8.constData(), static_cast<int>(utf8.size()), &raw, nullptr);
    if (rc != SQLITE_OK) {
        m_hasError = true;
        m_error = errorMessage(database);
        return;
    }
    m_handle.reset(raw);
}

Statement& Statement::bind(int index, const QString& value) {
    const QByteArray utf8 = value.toUtf8();
    // SQLITE_TRANSIENT: SQLite copies the bytes, because the QByteArray above
    // is gone by the time the statement runs.
    sqlite3_bind_text(
        m_handle.get(), index, utf8.constData(), static_cast<int>(utf8.size()), SQLITE_TRANSIENT);
    return *this;
}

Statement& Statement::bind(int index, const QByteArray& value) {
    sqlite3_bind_blob(
        m_handle.get(), index, value.constData(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
    return *this;
}

Statement& Statement::bind(int index, qint64 value) {
    sqlite3_bind_int64(m_handle.get(), index, value);
    return *this;
}

Statement& Statement::bind(int index, int value) {
    sqlite3_bind_int(m_handle.get(), index, value);
    return *this;
}

Statement& Statement::bind(int index, bool value) {
    sqlite3_bind_int(m_handle.get(), index, value ? 1 : 0);
    return *this;
}

Statement& Statement::bindNull(int index) {
    sqlite3_bind_null(m_handle.get(), index);
    return *this;
}

bool Statement::step() {
    if (!m_handle) {
        return false;
    }
    const int rc = sqlite3_step(m_handle.get());
    if (rc == SQLITE_ROW) {
        return true;
    }
    if (rc != SQLITE_DONE) {
        m_hasError = true;
        m_error = errorMessage(m_database);
    }
    return false;
}

bool Statement::execute() {
    if (!m_handle) {
        return false;
    }
    while (step()) {
        // A statement that unexpectedly returns rows is still run to
        // completion, so the database is not left mid-statement.
    }
    return !m_hasError;
}

QString Statement::columnText(int index) const {
    const auto* text = sqlite3_column_text(m_handle.get(), index);
    if (text == nullptr) {
        return {};
    }
    return QString::fromUtf8(reinterpret_cast<const char*>(text),
                             sqlite3_column_bytes(m_handle.get(), index));
}

QByteArray Statement::columnBlob(int index) const {
    const void* data = sqlite3_column_blob(m_handle.get(), index);
    const int size = sqlite3_column_bytes(m_handle.get(), index);
    if (data == nullptr || size <= 0) {
        return {};
    }
    return {static_cast<const char*>(data), size};
}

qint64 Statement::columnInt64(int index) const {
    return sqlite3_column_int64(m_handle.get(), index);
}

int Statement::columnInt(int index) const {
    return sqlite3_column_int(m_handle.get(), index);
}

bool Statement::columnBool(int index) const {
    return sqlite3_column_int(m_handle.get(), index) != 0;
}

bool Statement::columnIsNull(int index) const {
    return sqlite3_column_type(m_handle.get(), index) == SQLITE_NULL;
}

bool exec(sqlite3* database, const QString& sql, QString* error) {
    char* raw = nullptr;
    const int rc = sqlite3_exec(database, sql.toUtf8().constData(), nullptr, nullptr, &raw);
    if (rc != SQLITE_OK) {
        if (error != nullptr) {
            *error = raw != nullptr ? QString::fromUtf8(raw) : errorMessage(database);
        }
        sqlite3_free(raw);
        return false;
    }
    return true;
}

void rollbackQuietly(sqlite3* database) {
    QString ignored;
    static_cast<void>(exec(database, QStringLiteral("ROLLBACK;"), &ignored));
}

bool isCorruption(int resultCode) {
    const int primary = resultCode & 0xFF;
    return primary == SQLITE_CORRUPT || primary == SQLITE_NOTADB;
}

QString errorMessage(sqlite3* database) {
    const char* message = sqlite3_errmsg(database);
    return message != nullptr ? QString::fromUtf8(message) : QStringLiteral("unknown error");
}

int extendedErrorCode(sqlite3* database) {
    return sqlite3_extended_errcode(database);
}

} // namespace bazashi::app::sqlite
