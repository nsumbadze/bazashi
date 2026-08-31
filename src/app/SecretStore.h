// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include <cstdint>
#include <memory>

namespace bazashi::app {

enum class SecretStatus : std::uint8_t {
    Ok,
    /// No entry for that connection. Normal, not an error: it just means the
    /// user has not saved a password.
    NotFound,
    /// No Secret Service on this system, or it refused to start.
    Unavailable,
    /// The user dismissed the keyring prompt.
    Cancelled,
    Error,
};

struct SecretResult {
    SecretStatus status = SecretStatus::Error;
    QString value;
    QString message;

    [[nodiscard]] bool isOk() const noexcept { return status == SecretStatus::Ok; }
};

/// Stores connection passwords in the system Secret Service.
///
/// Asynchronous throughout, and that is the whole point. libsecret's
/// synchronous calls can block indefinitely on a locked keyring, and there is
/// no safe way to abandon one: a timeout cannot unblock a call that is already
/// blocked, destroying a running QThread is unsafe, destroying a joinable
/// std::thread terminates the process, and detaching risks callbacks outliving
/// application state. An asynchronous call with a GCancellable can simply be
/// abandoned, which is exactly what quitting requires. See docs/adr/0004.
///
/// Results come back by signal, keyed by connection id.
class SecretStore : public QObject {
    Q_OBJECT

public:
    ~SecretStore() override;

    /// The store for this process: libsecret when a Secret Service answers,
    /// otherwise one that stores nothing and says so.
    [[nodiscard]] static SecretStore& shared();

    /// Replaces the process-wide store. Tests use this to exercise the
    /// fallback path on a machine that does have a keyring.
    static void setSharedForTesting(std::unique_ptr<SecretStore> store);

    [[nodiscard]] virtual bool isAvailable() const = 0;

    /// Shown in the connection dialog, so the user knows where the password
    /// went -- or that it went nowhere.
    [[nodiscard]] virtual QString backendName() const = 0;

    virtual void
    store(const QString& connectionId, const QString& label, const QString& password) = 0;
    virtual void lookup(const QString& connectionId) = 0;
    virtual void clear(const QString& connectionId) = 0;

signals:
    void stored(const QString& connectionId, const bazashi::app::SecretResult& result);
    void looked(const QString& connectionId, const bazashi::app::SecretResult& result);
    void cleared(const QString& connectionId, const bazashi::app::SecretResult& result);

protected:
    SecretStore() = default;
};

/// The fallback when no Secret Service is available.
///
/// It stores nothing, on purpose. Writing a password to a file because the
/// keyring is missing would quietly turn "we never write credentials to disk"
/// into a lie; the user is asked for the password each session instead.
/// Passwords kept only for this run of the application.
///
/// Not a store at all in the persistence sense, which is the point: a
/// connection set to `UntilRestart` has its password here and nowhere else,
/// so quitting forgets it without anything having to be deleted.
class SessionPasswords {
public:
    [[nodiscard]] static SessionPasswords& shared();

    void remember(const QString& connectionId, const QString& password);
    [[nodiscard]] QString recall(const QString& connectionId) const;
    [[nodiscard]] bool has(const QString& connectionId) const;
    void forget(const QString& connectionId);

private:
    QHash<QString, QString> m_passwords;
};

class NoSecretStore final : public SecretStore {
    Q_OBJECT

public:
    [[nodiscard]] bool isAvailable() const override { return false; }
    [[nodiscard]] QString backendName() const override;

    void store(const QString& connectionId, const QString& label, const QString& password) override;
    void lookup(const QString& connectionId) override;
    void clear(const QString& connectionId) override;
};

} // namespace bazashi::app

Q_DECLARE_METATYPE(bazashi::app::SecretResult)
