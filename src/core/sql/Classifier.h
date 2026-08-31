// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

#include <cstdint>

namespace bazashi::core::sql {

/// What a statement appears to do.
///
/// **Advisory only.** This drives confirmation prompts and nothing else. It is
/// never the thing standing between a read-only connection and a write --
/// that is the server's job (ADR-0008) -- because a classifier is a guess
/// about text and the server is the authority on what actually ran.
enum class StatementKind : std::uint8_t {
    /// Reads only: SELECT, TABLE, VALUES, SHOW, a bare EXPLAIN.
    Read,
    /// INSERT, UPDATE, DELETE, MERGE, COPY ... FROM.
    Write,
    /// CREATE, ALTER, COMMENT: changes structure without discarding data.
    Structure,
    /// DROP, TRUNCATE. Discards data or objects outright.
    Destructive,
    /// GRANT, REVOKE, ALTER ROLE, CREATE ROLE.
    Permission,
    /// BEGIN, COMMIT, ROLLBACK, SAVEPOINT, SET.
    Session,
    /// Recognised, but nothing above fits: VACUUM, ANALYZE, CALL, DO.
    Utility,
    /// Not recognised. Treated as destructive wherever that matters, because
    /// the alternative is a client that waves through what it failed to read.
    Unknown,
};

[[nodiscard]] const char* toString(StatementKind kind) noexcept;

struct Classification {
    StatementKind kind = StatementKind::Unknown;

    /// True when the statement can change data or structure. `Unknown` counts:
    /// a guess that fails open is not a safety feature.
    [[nodiscard]] bool changesAnything() const noexcept {
        return kind != StatementKind::Read && kind != StatementKind::Session;
    }

    /// An UPDATE or DELETE with no WHERE clause -- the statement that empties
    /// a table when a fragment of it was meant. Called out separately because
    /// it deserves a prompt even where ordinary writes do not.
    bool unqualifiedWrite = false;

    /// The statement ran for real despite looking like a plan: `EXPLAIN
    /// ANALYZE DELETE ...` executes the delete. Anything that treats every
    /// EXPLAIN as a read is wrong about exactly the case that matters.
    bool executesDespiteExplain = false;

    /// The leading keyword as written, for a message that quotes the user's
    /// own SQL back at them rather than a category name.
    QString verb;
};

/// Classifies one statement. Comments, strings and dollar-quoted bodies are
/// skipped, leading CTEs are seen through, and an empty statement is `Read`.
[[nodiscard]] Classification classify(QStringView sql);

} // namespace bazashi::core::sql
