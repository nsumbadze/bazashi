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
      m_parent(parent) {
    app::SecretStore& secrets = app::SecretStore::shared();
    connect(&secrets, &app::SecretStore::stored, this, &ConnectionManager::onSecretStored);
    connect(&secrets, &app::SecretStore::cleared, this, &ConnectionManager::onSecretCleared);
}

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
    // For a saved password the connection opens when the keyring answers. A
    // synchronous read here would block the whole interface on a locked
    // keyring at startup, which is the worst possible moment.
    withPassword(connection->config(), connection, [connection](const QString& password) {
        connection->open(password);
    });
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
    // First, and whether or not there is a password to go with it: choosing a
    // policy that does not keep one is a decision about the entry already in
    // the keyring, and the field is usually left empty when making it.
    if (config.passwordPolicy != db::PasswordPolicy::Forever) {
        app::SecretStore::shared().clear(config.id);
    }
    if (config.passwordPolicy == db::PasswordPolicy::Never) {
        app::SessionPasswords::shared().forget(config.id);
    }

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
        app::SessionPasswords::shared().remember(config.id, password);
        return;
    case db::PasswordPolicy::Never:
        return;
    }
}

QString ConnectionManager::nameOf(const QString& connectionId) const {
    const auto it = std::ranges::find_if(m_connections, [&](const app::Connection* connection) {
        return connection->config().id == connectionId;
    });
    return it == m_connections.end() ? tr("a removed connection") : (*it)->config().name;
}

void ConnectionManager::onSecretStored(const QString& connectionId,
                                       const app::SecretResult& result) {
    if (result.isOk()) {
        return;
    }
    report(tr("Password not saved"),
           tr("The password for %1 was not saved in the system keyring, so it will be needed "
              "again next time.")
               .arg(nameOf(connectionId)),
           result.message);
}

void ConnectionManager::onSecretCleared(const QString& connectionId,
                                        const app::SecretResult& result) {
    if (result.isOk() || result.status == app::SecretStatus::NotFound) {
        return;
    }
    const QString text = tr("The saved password for %1 may still be in the system keyring: "
                            "removing it failed.")
                             .arg(nameOf(connectionId));
    if (result.status == app::SecretStatus::Unavailable) {
        // A desktop with no keyring running answers this way for every
        // connection that keeps no password. Worth a line, not a dialog.
        emit message(text);
        return;
    }
    report(tr("Password not removed"),
           text + QLatin1Char(' ') + tr("You can delete it with your keyring application."),
           result.message);
}

void ConnectionManager::report(const QString& title, const QString& text, const QString& detail) {
    // Not exec(): this answers something the user asked for a moment ago, and
    // may arrive while they are doing something else.
    auto* box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, &m_parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::PlainText);
    if (!detail.isEmpty()) {
        box->setText(text + QStringLiteral("\n\n") + detail);
    }
    box->open();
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
