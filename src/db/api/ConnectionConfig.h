// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>

#include <chrono>
#include <cstdint>
#include <vector>

namespace bazashi::db {

/// Which environment a connection points at.
///
/// This is a domain concept, not a UI preference. It drives accent colour, the
/// sidebar badge, the window title, confirmation thresholds and the read-only
/// default. A production connection has to be unmistakable *before* the user
/// types, which is only possible if the environment travels with the
/// connection rather than being looked up somewhere else.
enum class Environment : std::uint8_t {
    Development,
    Staging,
    Production,
};

[[nodiscard]] const char* toString(Environment environment) noexcept;
[[nodiscard]] Environment environmentFromString(QStringView text) noexcept;

/// How long a connection's password is kept.
///
/// A choice rather than a default, because the right answer differs by
/// machine: a keyring entry on a laptop you own is convenient, and on a shared
/// or forensically interesting machine it is a liability.
enum class PasswordPolicy : std::uint8_t {
    /// Never stored. Asked for each time the connection is opened.
    Never,
    /// Held in memory for as long as the application runs, and gone when it
    /// quits. Never written anywhere.
    UntilRestart,
    /// In the system keyring, so it survives a restart. The default, because
    /// it is what makes a saved connection actually reopen.
    Forever,
};

[[nodiscard]] const char* toString(PasswordPolicy policy) noexcept;
[[nodiscard]] PasswordPolicy passwordPolicyFromString(QStringView text) noexcept;

enum class SslMode : std::uint8_t {
    Disable,
    Allow,
    Prefer,
    Require,
    VerifyCa,
    VerifyFull,
};

[[nodiscard]] const char* toLibpqValue(SslMode mode) noexcept;
/// Anything unrecognised is `require`. A stored mode this version cannot read
/// must not become one that connects in the clear.
[[nodiscard]] SslMode sslModeFromString(QStringView text) noexcept;

/// Whether a host is this machine.
///
/// A loopback address or a unix socket path: traffic that never reaches a
/// network, and the one case where insisting on TLS breaks a working local
/// setup for no gain.
[[nodiscard]] bool isLocalHost(QStringView host) noexcept;

/// The SSL mode a *new* connection to `host` should start on.
///
/// `require` for anything off this machine. libpq's `prefer` -- the historical
/// default and what psql uses -- tries TLS and then **silently continues
/// without it** if the server declines, so a downgrade needs no more than a
/// server that says no. A user who wants that can still choose it; they should
/// not arrive at it by not choosing.
///
/// Not `verify-full`, which is stronger and correct, because it needs a CA the
/// user has to configure: defaulting to something that fails for everyone
/// teaches people to reach for `disable`.
[[nodiscard]] SslMode defaultSslModeFor(QStringView host) noexcept;

/// Everything needed to open a connection, except the password.
///
/// The password is deliberately absent. It lives in the system Secret Service
/// and is supplied at connect time (see ConnectionParameters::build), so that a
/// ConnectionConfig can be serialised into the workspace database without any
/// risk of writing a credential to disk.
struct ConnectionConfig {
    QString id; ///< Stable identifier; also the Secret Service lookup attribute.
    QString name;

    QString host = QStringLiteral("127.0.0.1");
    int port = 5432;
    QString database;
    QString user;

    SslMode sslMode = SslMode::Prefer;
    Environment environment = Environment::Development;

    /// Where this connection's password lives. Never the password itself --
    /// see the class comment.
    PasswordPolicy passwordPolicy = PasswordPolicy::Forever;

    /// Optional marker so a connection is recognisable at a glance in a
    /// sidebar of eight. A name from ui::icons::connectionIconNames(), or
    /// empty for the default. Stored as a name rather than an index so that
    /// reordering the set does not silently repaint every saved connection,
    /// and kept here rather than in a UI-side map so it travels with the
    /// connection into the workspace like everything else describing it.
    QString icon;

    /// Which schemas the sidebar lists for this connection.
    ///
    /// Empty means "every non-system schema", which is what a new connection
    /// wants and what most stay on. A server with three hundred schemas is a
    /// server whose tree is useless until this is set, so it travels with the
    /// connection into the workspace like everything else describing it.
    QStringList visibleSchemas;

    /// List pg_catalog and information_schema alongside the rest.
    bool showSystemSchemas = false;

    // --- SSH tunnel --------------------------------------------------------
    //
    // The database is reached through a port forwarded over SSH. `host` and
    // `port` above stay as the server sees itself -- what the tunnel forwards
    // *to* -- so turning the tunnel off does not require editing them back.

    bool sshEnabled = false;
    QString sshHost;
    int sshPort = 22;
    QString sshUser;
    /// A private key file. Empty means the agent, which is the better answer
    /// and the default: an agent key is unlocked once and never read by this
    /// process, and there is no passphrase for anything here to hold.
    QString sshKeyFile;

    /// Enforced at the session level and re-asserted before every execution.
    /// Defence in depth, not a guarantee -- only a read-only database role is
    /// authoritative. See docs/adr/0008.
    bool readOnly = false;

    /// Applied by our own timer, because libpq ignores the connect_timeout
    /// parameter when the connection is driven with PQconnectPoll.
    std::chrono::milliseconds connectTimeout{10000};

    /// Extra libpq keywords, restricted to the ones on the allowlist below.
    ///
    /// Anything that could change *where* the connection goes or *how* it is
    /// verified is refused, not merged: see isTuningParameter.
    QMap<QString, QString> extraParameters;

    [[nodiscard]] bool isValid() const;
    [[nodiscard]] QString validationError() const;

    /// "user@host:port/database" -- for window titles and log lines. Contains
    /// no credential by construction.
    [[nodiscard]] QString displayTarget() const;
};

/// Whether a libpq keyword is safe to accept from a stored configuration.
///
/// An **allowlist**, because a blocklist here is a list of the redirections
/// somebody has thought of. `hostaddr` sends the connection to a different
/// machine while keeping the hostname TLS verifies against; `service` loads an
/// entire connection definition from a file; `sslmode` and `sslrootcert`
/// downgrade or misdirect verification; `passfile` points libpq at another
/// `.pgpass`. Each of those turns a saved connection into somewhere else
/// entirely, which is the shape of the DSN-injection advisories other clients
/// have had.
///
/// What remains is the set that can only affect timing and labelling: nothing
/// on it can change the host, the credentials, or the cryptography.
[[nodiscard]] bool isTuningParameter(QStringView keyword) noexcept;

/// Whether an edit changes something a live session cannot adopt.
///
/// Name, environment and icon are descriptions and change freely. Host, port,
/// database, user, SSL mode, read-only and the connect timeout are properties
/// of the session itself, and an open session keeps the ones it was opened
/// with. Telling the user which of the two they just did is the difference
/// between an honest client and one that appears to have moved to another
/// server without doing anything.
[[nodiscard]] bool requiresReconnect(const ConnectionConfig& before,
                                     const ConnectionConfig& after) noexcept;

/// The NULL-terminated keyword and value arrays that PQconnectStartParams wants,
/// with storage that outlives the call.
///
/// A connection URI is never built. A URI containing a password ends up in log
/// lines, error messages and crash dumps; the keyword/value form keeps the
/// credential in one place we control. It never reaches argv or the environment
/// either -- both are readable by other processes on the same machine.
class ConnectionParameters {
public:
    ConnectionParameters() = default;
    ~ConnectionParameters();

    ConnectionParameters(const ConnectionParameters&) = delete;
    ConnectionParameters& operator=(const ConnectionParameters&) = delete;
    ConnectionParameters(ConnectionParameters&& other) noexcept;
    ConnectionParameters& operator=(ConnectionParameters&& other) noexcept;

    /// Builds the arrays. An empty password is omitted entirely rather than
    /// passed as an empty string, so that .pgpass and peer authentication keep
    /// working.
    [[nodiscard]] static ConnectionParameters build(const ConnectionConfig& config,
                                                    const QString& password);

    [[nodiscard]] const char* const* keywords() const noexcept { return m_keywordPointers.data(); }
    [[nodiscard]] const char* const* values() const noexcept { return m_valuePointers.data(); }

    /// Every keyword present, in order. Used by tests and diagnostics.
    [[nodiscard]] QStringList keywordList() const;

    /// The same connection as one conninfo string, for the PostgreSQL client
    /// tools. Every parameter a session gets is in it -- the SSL mode and the
    /// read-only option above all -- because a dump that reaches the server on
    /// weaker terms than the session beside it is a downgrade nobody asked for.
    ///
    /// Never holds a password: this ends up in argv. Values are quoted, so
    /// none of them can introduce a keyword of its own.
    [[nodiscard]] static QString conninfo(const ConnectionConfig& config);

    /// Renders the parameters with the password replaced. Safe to log; this is
    /// the only rendering of a connection that anything is allowed to print.
    [[nodiscard]] QString toRedactedString() const;

private:
    void rebuildPointers();
    void wipeSecrets() noexcept;

    std::vector<QByteArray> m_keywords;
    std::vector<QByteArray> m_values;
    std::vector<const char*> m_keywordPointers;
    std::vector<const char*> m_valuePointers;

    /// Index into m_values of the password entry, if there is one. Used to wipe
    /// it on destruction and to redact it when printing.
    std::size_t m_passwordIndex = kNoPassword;

    static constexpr std::size_t kNoPassword = static_cast<std::size_t>(-1);
};

} // namespace bazashi::db
