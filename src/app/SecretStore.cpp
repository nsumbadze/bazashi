// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SecretStore.h"

#include <QCoreApplication>
#include <QTimer>

#if BAZASHI_WITH_LIBSECRET
#    include "app/LibsecretStore.h"
#endif

namespace bazashi::app {
namespace {

std::unique_ptr<SecretStore>& storage() {
    static std::unique_ptr<SecretStore> store;
    return store;
}

} // namespace

SecretStore::~SecretStore() = default;

SecretStore& SecretStore::shared() {
    std::unique_ptr<SecretStore>& store = storage();
    if (!store) {
#if BAZASHI_WITH_LIBSECRET
        store = std::make_unique<LibsecretStore>();
#else
        store = std::make_unique<NoSecretStore>();
#endif
        qAddPostRoutine([] { storage().reset(); });
    }
    return *store;
}

void SecretStore::setSharedForTesting(std::unique_ptr<SecretStore> store) {
    storage() = std::move(store);
}

QString NoSecretStore::backendName() const {
    return QStringLiteral("none (passwords are not saved)");
}

void NoSecretStore::store(const QString& connectionId,
                          const QString& /*label*/,
                          const QString& /*password*/) {
    // Deliberately stores nothing. Falling back to a file because the keyring
    // is missing would turn "credentials never touch disk" into a lie, and the
    // user would have no way to know it had happened.
    const SecretResult result{
        .status = SecretStatus::Unavailable,
        .value = {},
        .message = QStringLiteral("No system keyring is available, so the password was not "
                                  "saved. You will be asked for it each session.")};
    QTimer::singleShot(
        0, this, [this, connectionId, result] { emit stored(connectionId, result); });
}

void NoSecretStore::lookup(const QString& connectionId) {
    const SecretResult result{.status = SecretStatus::Unavailable,
                              .value = {},
                              .message = QStringLiteral("No system keyring is available.")};
    QTimer::singleShot(
        0, this, [this, connectionId, result] { emit looked(connectionId, result); });
}

void NoSecretStore::clear(const QString& connectionId) {
    // Nothing was stored, so nothing needs clearing -- and reporting failure
    // would make "forget this password" look broken when it succeeded.
    const SecretResult result{.status = SecretStatus::Ok, .value = {}, .message = {}};
    QTimer::singleShot(
        0, this, [this, connectionId, result] { emit cleared(connectionId, result); });
}

SessionPasswords& SessionPasswords::shared() {
    static SessionPasswords instance;
    return instance;
}

void SessionPasswords::remember(const QString& connectionId, const QString& password) {
    m_passwords.insert(connectionId, password);
}

QString SessionPasswords::recall(const QString& connectionId) const {
    return m_passwords.value(connectionId);
}

bool SessionPasswords::has(const QString& connectionId) const {
    return m_passwords.contains(connectionId);
}

void SessionPasswords::forget(const QString& connectionId) {
    m_passwords.remove(connectionId);
}

} // namespace bazashi::app
