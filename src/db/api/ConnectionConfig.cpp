// SPDX-License-Identifier: GPL-3.0-or-later
#include "db/api/ConnectionConfig.h"

#include <QHostAddress>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <utility>

#include "db/api/Capabilities.h"

namespace bazashi::db {
namespace {

/// Overwrites a byte array's storage before it is released.
///
/// A plain clear() would leave the password bytes in the freed allocation, where
/// they can survive into a core dump or a later heap read. The volatile pointer
/// stops the compiler from eliding the writes as dead stores.
void wipe(QByteArray& bytes) noexcept {
    volatile char* data = bytes.data();
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        data[i] = '\0';
    }
    bytes.clear();
}

} // namespace

const char* toString(Environment environment) noexcept {
    switch (environment) {
    case Environment::Development:
        return "development";
    case Environment::Staging:
        return "staging";
    case Environment::Production:
        return "production";
    }
    return "development";
}

Environment environmentFromString(QStringView text) noexcept {
    if (text.compare(QLatin1String("production"), Qt::CaseInsensitive) == 0) {
        return Environment::Production;
    }
    if (text.compare(QLatin1String("staging"), Qt::CaseInsensitive) == 0) {
        return Environment::Staging;
    }
    // An unrecognised value must not silently become Production, and must not
    // silently downgrade a Production connection either -- but a stored value we
    // cannot parse is a corrupt row, and Development is the choice that fails
    // safe against accidentally treating a dev box as protected.
    return Environment::Development;
}

const char* toLibpqValue(SslMode mode) noexcept {
    switch (mode) {
    case SslMode::Disable:
        return "disable";
    case SslMode::Allow:
        return "allow";
    case SslMode::Prefer:
        return "prefer";
    case SslMode::Require:
        return "require";
    case SslMode::VerifyCa:
        return "verify-ca";
    case SslMode::VerifyFull:
        return "verify-full";
    }
    return "require";
}

SslMode sslModeFromString(QStringView text) noexcept {
    if (text.compare(QLatin1String("disable"), Qt::CaseInsensitive) == 0) {
        return SslMode::Disable;
    }
    if (text.compare(QLatin1String("allow"), Qt::CaseInsensitive) == 0) {
        return SslMode::Allow;
    }
    if (text.compare(QLatin1String("prefer"), Qt::CaseInsensitive) == 0) {
        return SslMode::Prefer;
    }
    if (text.compare(QLatin1String("require"), Qt::CaseInsensitive) == 0) {
        return SslMode::Require;
    }
    if (text.compare(QLatin1String("verify-ca"), Qt::CaseInsensitive) == 0) {
        return SslMode::VerifyCa;
    }
    if (text.compare(QLatin1String("verify-full"), Qt::CaseInsensitive) == 0) {
        return SslMode::VerifyFull;
    }
    return SslMode::Require;
}

bool ConnectionConfig::isValid() const {
    return validationError().isEmpty();
}

bool isLocalHost(QStringView host) noexcept {
    const QString trimmed = host.trimmed().toString();
    if (trimmed.isEmpty()) {
        return true;
    }
    // A path is a unix socket directory, which never touches a network.
    if (trimmed.startsWith(QLatin1Char('/'))) {
        return true;
    }
    if (trimmed.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0) {
        return true;
    }

    const QHostAddress address(trimmed);
    return !address.isNull() && address.isLoopback();
}

SslMode defaultSslModeFor(QStringView host) noexcept {
    return isLocalHost(host) ? SslMode::Prefer : SslMode::Require;
}

QString ConnectionConfig::validationError() const {
    if (host.trimmed().isEmpty()) {
        return QStringLiteral("A host is required.");
    }
    if (port <= 0 || port > 65535) {
        return QStringLiteral("Port must be between 1 and 65535.");
    }
    if (database.trimmed().isEmpty()) {
        return QStringLiteral("A database name is required.");
    }
    // The client tools, and libpq when asked to, read a database name holding
    // either of these as a whole connection string: `host=elsewhere` would be
    // a destination, not a name.
    if (database.contains(QLatin1Char('=')) || database.contains(QLatin1String("://"))) {
        return QStringLiteral("A database name cannot contain \"=\" or \"://\": PostgreSQL tools "
                              "read such a name as a connection string.");
    }
    if (user.trimmed().isEmpty()) {
        return QStringLiteral("A user name is required.");
    }
    if (sshEnabled) {
        // ssh reads a word starting with a dash as an option, and it has
        // options that run a program. No host or user name starts with one.
        if (sshHost.startsWith(QLatin1Char('-'))) {
            return QStringLiteral("The SSH host cannot start with \"-\".");
        }
        if (sshUser.startsWith(QLatin1Char('-'))) {
            return QStringLiteral("The SSH user cannot start with \"-\".");
        }
    }
    if (connectTimeout <= std::chrono::milliseconds::zero()) {
        return QStringLiteral("The connect timeout must be positive.");
    }

    // Named rather than silently dropped. A keyword that is refused and not
    // reported looks like a setting that had no effect, which is how somebody
    // concludes the connection ignored their sslmode and stops checking.
    for (auto it = extraParameters.constBegin(); it != extraParameters.constEnd(); ++it) {
        if (!isTuningParameter(it.key())) {
            return QStringLiteral(
                       "\"%1\" is not accepted as an extra parameter: it could change where "
                       "this connection goes or how it is verified. Set the host, port, SSL "
                       "mode and SSH tunnel in the fields above instead.")
                .arg(it.key());
        }
    }
    return {};
}

QString ConnectionConfig::displayTarget() const {
    return QStringLiteral("%1@%2:%3/%4").arg(user, host, QString::number(port), database);
}

const char* toString(PasswordPolicy policy) noexcept {
    switch (policy) {
    case PasswordPolicy::Never:
        return "never";
    case PasswordPolicy::UntilRestart:
        return "until-restart";
    case PasswordPolicy::Forever:
        return "forever";
    }
    return "forever";
}

PasswordPolicy passwordPolicyFromString(QStringView text) noexcept {
    if (text.compare(QLatin1StringView("never"), Qt::CaseInsensitive) == 0) {
        return PasswordPolicy::Never;
    }
    if (text.compare(QLatin1StringView("until-restart"), Qt::CaseInsensitive) == 0) {
        return PasswordPolicy::UntilRestart;
    }
    // Anything unrecognised keeps the connection working rather than silently
    // forgetting a password the user asked to be remembered.
    return PasswordPolicy::Forever;
}

bool requiresReconnect(const ConnectionConfig& before, const ConnectionConfig& after) noexcept {
    return before.host != after.host || before.port != after.port ||
           before.database != after.database || before.user != after.user ||
           before.sslMode != after.sslMode || before.readOnly != after.readOnly ||
           before.connectTimeout != after.connectTimeout ||
           before.extraParameters != after.extraParameters;
}

bool isTuningParameter(QStringView keyword) noexcept {
    // Timing and labelling only. Nothing here can move the connection, change
    // who it authenticates as, or alter what is verified.
    static const QSet<QString> kAllowed = {
        QStringLiteral("application_name"),
        QStringLiteral("fallback_application_name"),
        QStringLiteral("keepalives"),
        QStringLiteral("keepalives_idle"),
        QStringLiteral("keepalives_interval"),
        QStringLiteral("keepalives_count"),
        QStringLiteral("tcp_user_timeout"),
        QStringLiteral("target_session_attrs"),
    };
    return kAllowed.contains(keyword.toString().toLower());
}

ConnectionParameters::~ConnectionParameters() {
    wipeSecrets();
}

ConnectionParameters::ConnectionParameters(ConnectionParameters&& other) noexcept
    : m_keywords(std::move(other.m_keywords)),
      m_values(std::move(other.m_values)),
      m_passwordIndex(other.m_passwordIndex) {
    other.m_passwordIndex = kNoPassword;
    other.m_keywordPointers.clear();
    other.m_valuePointers.clear();
    // The pointer arrays index into our own storage, so they are rebuilt rather
    // than moved: a moved-from vector's data() is not ours to point at.
    rebuildPointers();
}

ConnectionParameters& ConnectionParameters::operator=(ConnectionParameters&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    wipeSecrets();
    m_keywords = std::move(other.m_keywords);
    m_values = std::move(other.m_values);
    m_passwordIndex = other.m_passwordIndex;
    other.m_passwordIndex = kNoPassword;
    other.m_keywordPointers.clear();
    other.m_valuePointers.clear();
    rebuildPointers();
    return *this;
}

void ConnectionParameters::wipeSecrets() noexcept {
    if (m_passwordIndex != kNoPassword && m_passwordIndex < m_values.size()) {
        wipe(m_values[m_passwordIndex]);
    }
    m_passwordIndex = kNoPassword;
}

void ConnectionParameters::rebuildPointers() {
    m_keywordPointers.clear();
    m_valuePointers.clear();
    m_keywordPointers.reserve(m_keywords.size() + 1);
    m_valuePointers.reserve(m_values.size() + 1);

    for (std::size_t i = 0; i < m_keywords.size(); ++i) {
        m_keywordPointers.push_back(m_keywords[i].constData());
        m_valuePointers.push_back(m_values[i].constData());
    }
    // libpq reads until it sees a null keyword.
    m_keywordPointers.push_back(nullptr);
    m_valuePointers.push_back(nullptr);
}

ConnectionParameters ConnectionParameters::build(const ConnectionConfig& config,
                                                 const QString& password) {
    ConnectionParameters parameters;

    const auto append = [&parameters](const char* keyword, const QString& value) {
        parameters.m_keywords.emplace_back(keyword);
        parameters.m_values.emplace_back(value.toUtf8());
    };

    append("host", config.host);
    append("port", QString::number(config.port));
    append("dbname", config.database);
    append("user", config.user);
    append("sslmode", QString::fromUtf8(toLibpqValue(config.sslMode)));

    // Never hand over the password itself. A server that asks for it in the
    // clear gets a refusal instead: nothing short of verify-full proves who is
    // asking, and an impostor only has to ask. MD5 and SCRAM send a proof of
    // the password, and trust, peer and certificates send nothing.
    if (Capabilities::forCompiledLibpq().requireAuth) {
        append("require_auth", QStringLiteral("!password"));
    }

    // Everything downstream assumes UTF-8: cell bytes are handed to
    // QString::fromUtf8 only after the connection has confirmed this took
    // effect, and PostgreSQL's error positions are counted in characters.
    append("client_encoding", QStringLiteral("UTF8"));

    // Session-level read-only, applied from the very first statement rather
    // than after connect, so there is no window in which a write could slip
    // through. It is re-asserted before each execution as well, because a user
    // can SET it back within their own session.
    if (config.readOnly) {
        append("options", QStringLiteral("-c default_transaction_read_only=on"));
    }

    for (auto it = config.extraParameters.constBegin(); it != config.extraParameters.constEnd();
         ++it) {
        // Allowlisted, not blocklisted. Everything above -- the host, the SSL
        // mode, the read-only options string -- can be overridden by a later
        // keyword of the same name, so anything that could change where this
        // connection goes or how it is verified never reaches libpq at all.
        // ConnectionConfig::validationError names what was refused, so a
        // rejected keyword is visible rather than quietly missing.
        if (!isTuningParameter(it.key())) {
            continue;
        }
        parameters.m_keywords.emplace_back(it.key().toUtf8());
        parameters.m_values.emplace_back(it.value().toUtf8());
    }

    // An empty password is omitted rather than passed as an empty string, so
    // that .pgpass, peer and trust authentication keep working.
    if (!password.isEmpty()) {
        parameters.m_passwordIndex = parameters.m_values.size();
        parameters.m_keywords.emplace_back("password");
        parameters.m_values.emplace_back(password.toUtf8());
    }

    parameters.rebuildPointers();
    return parameters;
}

QString ConnectionParameters::conninfo(const ConnectionConfig& config) {
    // Built from the parameters a session would use rather than listed again
    // here, so a keyword added to build() cannot be forgotten by the tools.
    const ConnectionParameters parameters = build(config, QString());

    QStringList parts;
    parts.reserve(static_cast<qsizetype>(parameters.m_keywords.size()));
    for (std::size_t i = 0; i < parameters.m_keywords.size(); ++i) {
        QString value = QString::fromUtf8(parameters.m_values[i]);
        value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        value.replace(QLatin1Char('\''), QStringLiteral("\\'"));
        parts.append(
            QStringLiteral("%1='%2'").arg(QString::fromUtf8(parameters.m_keywords[i]), value));
    }
    return parts.join(QLatin1Char(' '));
}

QStringList ConnectionParameters::keywordList() const {
    QStringList result;
    result.reserve(static_cast<qsizetype>(m_keywords.size()));
    for (const QByteArray& keyword : m_keywords) {
        result.append(QString::fromUtf8(keyword));
    }
    return result;
}

QString ConnectionParameters::toRedactedString() const {
    QStringList parts;
    parts.reserve(static_cast<qsizetype>(m_keywords.size()));

    for (std::size_t i = 0; i < m_keywords.size(); ++i) {
        const QString keyword = QString::fromUtf8(m_keywords[i]);
        const QString value =
            (i == m_passwordIndex) ? QStringLiteral("<redacted>") : QString::fromUtf8(m_values[i]);
        parts.append(QStringLiteral("%1=%2").arg(keyword, value));
    }
    return parts.join(QLatin1Char(' '));
}

} // namespace bazashi::db
