// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include <cstdint>
#include <optional>

namespace bazashi::core {

/// Where in the user's editor an error points.
///
/// PostgreSQL reports error positions as a 1-based *character* offset into the
/// statement it was given. Qt text editors address text as UTF-16 code units
/// into the whole buffer. These two coordinate systems are not the same, and
/// conflating them puts the caret in the wrong place for any query containing
/// non-ASCII text. Everything in this struct is already converted to editor
/// coordinates; see QuerySourceSpan for the conversion itself.
struct SourceLocation {
    int offsetUtf16 = 0; ///< Offset into the editor buffer, in UTF-16 code units.
    int lineOneBased = 1;
    int columnOneBased = 1;
};

enum class ErrorKind : std::uint8_t {
    None,
    /// Could not reach or authenticate against the server. Frequently has no
    /// SQLSTATE at all: DNS failures, refused sockets and TLS setup problems
    /// never reach a PostgreSQL backend to produce one.
    Connection,
    /// libpq or the wire protocol misbehaved.
    Protocol,
    /// The server rejected the statement. Always carries a SQLSTATE.
    Server,
    /// The user cancelled, and the server confirmed it (SQLSTATE 57014).
    Cancelled,
    /// Local workspace, settings or history storage failed.
    LocalState,
    /// A local result row or memory budget was reached.
    ResourceLimit,
    /// The Secret Service refused, was unavailable, or the user dismissed it.
    Secret,
    /// The connection configuration itself is unusable.
    Config,
    /// A file or text the user supplied cannot be used as it is: a script
    /// with a COMMIT in it, a CSV with a ragged line.
    Input,
    /// A bug in bazashi.
    Internal,
};

/// A failure that is worth showing to a person.
///
/// `nextAction` is not decoration. Product principle 7 says errors must tell the
/// user what to do next, and a struct field is the only version of that rule
/// which survives contact with a growing codebase -- a convention decays, a
/// field that every construction site has to fill in does not.
class Error {
public:
    Error() = default;

    Error(ErrorKind kind, QString message)
        : m_kind(kind),
          m_message(std::move(message)) {}

    [[nodiscard]] bool isError() const noexcept { return m_kind != ErrorKind::None; }

    [[nodiscard]] ErrorKind kind() const noexcept { return m_kind; }

    /// SQLSTATE, when PostgreSQL supplied one. Empty is normal and expected:
    /// connection-level failures usually have no SQLSTATE.
    [[nodiscard]] const QString& sqlState() const noexcept { return m_sqlState; }

    [[nodiscard]] const QString& message() const noexcept { return m_message; }

    [[nodiscard]] const QString& detail() const noexcept { return m_detail; }

    [[nodiscard]] const QString& hint() const noexcept { return m_hint; }

    [[nodiscard]] const QString& nextAction() const noexcept { return m_nextAction; }

    [[nodiscard]] const std::optional<SourceLocation>& location() const noexcept {
        return m_location;
    }

    // Builder setters are rvalue-qualified: an Error is finished at the point of
    // construction, not mutated afterwards by whoever happens to be holding it.
    Error&& withSqlState(QString value) && {
        m_sqlState = std::move(value);
        return std::move(*this);
    }

    Error&& withDetail(QString value) && {
        m_detail = std::move(value);
        return std::move(*this);
    }

    Error&& withHint(QString value) && {
        m_hint = std::move(value);
        return std::move(*this);
    }

    Error&& withNextAction(QString value) && {
        m_nextAction = std::move(value);
        return std::move(*this);
    }

    Error&& withLocation(SourceLocation value) && {
        m_location = value;
        return std::move(*this);
    }

    /// One-line rendering for logs and status strips. Includes the SQLSTATE only
    /// when there is one, rather than printing an empty pair of brackets.
    [[nodiscard]] QString toDisplayString() const;

    [[nodiscard]] static Error cancelled();

private:
    ErrorKind m_kind = ErrorKind::None;
    QString m_sqlState;
    QString m_message;
    QString m_detail;
    QString m_hint;
    QString m_nextAction;
    std::optional<SourceLocation> m_location;
};

[[nodiscard]] const char* toString(ErrorKind kind) noexcept;

} // namespace bazashi::core
