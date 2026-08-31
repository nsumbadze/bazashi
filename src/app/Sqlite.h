// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QString>

#include <memory>

struct sqlite3;
struct sqlite3_stmt;

namespace bazashi::app::sqlite {

/// Owning handles for the two SQLite types that leak if you look away.
///
/// A raw sqlite3* or sqlite3_stmt* in a member or a local is a bug: every
/// migration and query below has early-return paths where a manual finalize
/// would eventually be missed.

struct DatabaseDeleter {
    void operator()(sqlite3* handle) const noexcept;
};

struct StatementDeleter {
    void operator()(sqlite3_stmt* handle) const noexcept;
};

using DatabasePtr = std::unique_ptr<sqlite3, DatabaseDeleter>;
using StatementPtr = std::unique_ptr<sqlite3_stmt, StatementDeleter>;

/// A prepared statement with typed binding and stepping.
///
/// Values are always bound, never interpolated. Unlike the catalog queries --
/// which select *by* name and cannot use parameters everywhere -- everything
/// here is ordinary data, so there is no reason to compose SQL by hand.
class Statement {
public:
    Statement() = default;
    Statement(sqlite3* database, const QString& sql);

    [[nodiscard]] bool isValid() const noexcept { return m_handle != nullptr; }
    [[nodiscard]] QString lastError() const { return m_error; }

    Statement& bind(int index, const QString& value);
    Statement& bind(int index, const QByteArray& value);
    Statement& bind(int index, qint64 value);
    Statement& bind(int index, int value);
    Statement& bind(int index, bool value);
    Statement& bindNull(int index);

    /// True while there is a row. Returns false at the end and on error; check
    /// hasError() to tell those apart.
    [[nodiscard]] bool step();

    /// Runs a statement that returns no rows.
    [[nodiscard]] bool execute();

    [[nodiscard]] bool hasError() const noexcept { return m_hasError; }

    [[nodiscard]] QString columnText(int index) const;
    [[nodiscard]] QByteArray columnBlob(int index) const;
    [[nodiscard]] qint64 columnInt64(int index) const;
    [[nodiscard]] int columnInt(int index) const;
    [[nodiscard]] bool columnBool(int index) const;
    [[nodiscard]] bool columnIsNull(int index) const;

private:
    StatementPtr m_handle;
    sqlite3* m_database = nullptr;
    QString m_error;
    bool m_hasError = false;
};

/// Runs a statement with no parameters and no results.
[[nodiscard]] bool exec(sqlite3* database, const QString& sql, QString* error = nullptr);

/// Rolls a failed transaction back, deliberately discarding the result.
///
/// The only caller is an error path that already holds the error worth
/// reporting. If the rollback itself fails the connection is beyond saving and
/// a second message would bury the first, so this is the one place where not
/// checking is the correct behaviour -- spelled out as a named function rather
/// than as a bare cast, so it reads as a decision instead of an oversight.
void rollbackQuietly(sqlite3* database);

/// The last error, and whether it means the file is genuinely corrupt.
///
/// Only SQLITE_CORRUPT and SQLITE_NOTADB count. A read-only filesystem, a full
/// disk, a lock conflict or a general I/O error are all recoverable conditions
/// with real explanations, and treating them as corruption would destroy a
/// user's workspace in order to "fix" a full disk.
[[nodiscard]] bool isCorruption(int resultCode);
[[nodiscard]] QString errorMessage(sqlite3* database);
[[nodiscard]] int extendedErrorCode(sqlite3* database);

} // namespace bazashi::app::sqlite
