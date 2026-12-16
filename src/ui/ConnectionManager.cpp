// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ConnectionManager.h"

#include <QCoreApplication>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>

#include <algorithm>
#include <memory>

#include "app/Connection.h"
#include "app/SecretStore.h"
#include "app/WorkspaceStore.h"
#include "ui/DialogRunner.h"

namespace bazashi::ui {

ConnectionManager::ConnectionManager(app::WorkspaceStore& workspace, QWidget& parent)
    : QObject(&parent),
      m_workspace(workspace),
      m_parent(parent) {}

ConnectionManager::~ConnectionManager() {
    // Connections own sessions on I/O threads; tear them down before the
    // widgets that reference them. Deleted rather than deleteLater()d: there
    // is no event loop left to run a deferred deletion at this point.
    for (app::Connection* connection : m_connections) {
        delete connection;
    }
    m_connections.clear();
}

app::Connection* ConnectionManager::add(const db::ConnectionConfig& config,
                                        const QString& password) {
    auto* connection = new app::Connection(config);
    m_connections.push_back(connection);
    emit added(connection, true);
    connection->open(password);
    return connection;
}

app::Connection* ConnectionManager::addSaved(const db::ConnectionConfig& config) {
    auto* connection = new app::Connection(config);
    m_connections.push_back(connection);
    emit added(connection, false);
    reopen(connection);
    return connection;
}

void ConnectionManager::reopen(app::Connection* connection) {
    const db::ConnectionConfig& config = connection->config();

    if (config.passwordPolicy != db::PasswordPolicy::Forever) {
        // Nothing to fetch: it is either in memory for this run, or the user
        // asked to be prompted. Either way the keyring is not involved.
        const QString remembered = app::SessionPasswords::shared().recall(config.id);
        connection->open(remembered.isEmpty() ? askForPassword(config) : remembered);
        return;
    }

    // The password is fetched asynchronously; the connection opens when it
    // arrives. A synchronous keyring read here would block the whole interface
    // on a locked keyring at startup, which is the worst possible moment.
    app::SecretStore& secrets = app::SecretStore::shared();
    const QString connectionId = config.id;

    connect(
        &secrets,
        &app::SecretStore::looked,
        connection,
        [connection, connectionId](const QString& id, const app::SecretResult& result) {
            if (id != connectionId) {
                return;
            }
            // NotFound and Unavailable both mean "no saved password"; the
            // server may still accept a .pgpass entry or peer authentication,
            // so the attempt is made either way.
            connection->open(result.isOk() ? result.value : QString());
        },
        Qt::SingleShotConnection);

    secrets.lookup(connectionId);
}

void ConnectionManager::forget(app::Connection* connection) {
    if (connection == nullptr) {
        return;
    }
    const db::ConnectionConfig config = connection->config();

    // Listeners drop their pointers while the object is still alive: tabs hold
    // one, so do tree rows and the completion catalog, and every one of them
    // would outlive it otherwise.
    emit removing(connection);
    std::erase(m_connections, connection);

    if (m_workspaceUsable && !m_workspace.removeConnection(config.id)) {
        QMessageBox::warning(&m_parent,
                             tr("Connection not removed"),
                             tr("It is gone from this session, but could not be removed from "
                                "the workspace: %1\n\nIt may come back on the next launch.")
                                 .arg(m_workspace.lastError()));
    }

    // The keyring entry goes too. Leaving a password behind for a connection
    // the user deleted is the opposite of what they asked for.
    app::SecretStore::shared().clear(config.id);
    app::SessionPasswords::shared().forget(config.id);

    connection->close();
    connection->deleteLater();
}

QString ConnectionManager::rememberedPassword(const db::ConnectionConfig& config) {
    return app::SessionPasswords::shared().recall(config.id);
}

void ConnectionManager::remember(const db::ConnectionConfig& config, const QString& password) {
    // An empty password is not stored at all: there would be nothing to
    // remember, and an empty keyring entry would mask a .pgpass entry that
    // does work.
    if (password.isEmpty()) {
        return;
    }

    switch (config.passwordPolicy) {
    case db::PasswordPolicy::Forever:
        app::SecretStore::shared().store(
            config.id,
            QCoreApplication::translate("bazashi::ui::ConnectionManager", "%1 (%2)")
                .arg(config.name, config.displayTarget()),
            password);
        return;
    case db::PasswordPolicy::UntilRestart:
        // Memory only. Anything already in the keyring for this connection is
        // removed, because the user has just said not to keep it there.
        app::SessionPasswords::shared().remember(config.id, password);
        app::SecretStore::shared().clear(config.id);
        return;
    case db::PasswordPolicy::Never:
        app::SessionPasswords::shared().forget(config.id);
        app::SecretStore::shared().clear(config.id);
        return;
    }
}

void ConnectionManager::withPassword(const db::ConnectionConfig& config,
                                     QObject* context,
                                     std::function<void(const QString&)> then) {
    if (config.passwordPolicy != db::PasswordPolicy::Forever) {
        const QString remembered = app::SessionPasswords::shared().recall(config.id);
        then(remembered.isEmpty() ? askForPassword(config) : remembered);
        return;
    }
    app::SecretStore& secrets = app::SecretStore::shared();
    const QString connectionId = config.id;
    // Disconnected on the matching answer, not the first one: a single-shot
    // connection would be spent by another connection's lookup and leave this
    // one waiting forever.
    auto handle = std::make_shared<QMetaObject::Connection>();
    *handle = connect(&secrets,
                      &app::SecretStore::looked,
                      context,
                      [handle, connectionId, then = std::move(then)](
                          const QString& id, const app::SecretResult& result) {
                          if (id != connectionId) {
                              return;
                          }
                          QObject::disconnect(*handle);
                          then(result.isOk() ? result.value : QString());
                      });
    secrets.lookup(connectionId);
}

QString ConnectionManager::askForPassword(const db::ConnectionConfig& config) {
    // The prompt for a connection that keeps nothing. There is nothing to show
    // until it is answered.
    QInputDialog prompt(&m_parent);
    prompt.setWindowTitle(tr("Password"));
    prompt.setLabelText(tr("Password for %1").arg(config.displayTarget()));
    prompt.setTextEchoMode(QLineEdit::NoEcho);
    prompt.setInputMode(QInputDialog::TextInput);
    if (runDialog(prompt) != QDialog::Accepted) {
        return {};
    }
    return prompt.textValue();
}

} // namespace bazashi::ui
