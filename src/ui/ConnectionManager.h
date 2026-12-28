// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <vector>

#include "db/api/ConnectionConfig.h"

class QWidget;

namespace bazashi::app {
class Connection;
class WorkspaceStore;
struct SecretResult;
} // namespace bazashi::app

namespace bazashi::ui {

/// Opening, closing and remembering connections.
///
/// Pulled out of MainWindow, which held this alongside tabs, commands, the
/// sidebar and every dialog. It is the security-relevant cluster in the
/// interface -- where a password comes from, where it is allowed to go, and
/// what is destroyed when a connection is forgotten -- and that is worth
/// having somewhere with a name on it rather than spread through a window.
///
/// It owns the connections and nothing else. The window still decides what a
/// connection *means* to the tabs and the sidebar; this decides only how one
/// comes into being and how it goes away.
class ConnectionManager : public QObject {
    Q_OBJECT

public:
    ConnectionManager(app::WorkspaceStore& workspace, QWidget& parent);
    ~ConnectionManager() override;

    [[nodiscard]] const std::vector<app::Connection*>& all() const noexcept {
        return m_connections;
    }
    [[nodiscard]] bool empty() const noexcept { return m_connections.empty(); }

    /// Whether the workspace database is in a state worth writing to. Set by
    /// the window once it has opened it; until then nothing is persisted.
    void setWorkspaceUsable(bool usable) noexcept { m_workspaceUsable = usable; }

    /// Opens a connection with a password already in hand.
    app::Connection* add(const db::ConnectionConfig& config, const QString& password);

    /// Creates a saved connection and opens it by its retention policy. The
    /// object exists before the password does, so the sidebar can show the
    /// connection while the keyring is still being read.
    app::Connection* addSaved(const db::ConnectionConfig& config);

    /// Finds the password by policy -- memory, keyring or a prompt -- and
    /// opens the connection with it. Shared by startup restore and Reconnect,
    /// so the two cannot disagree about where a password comes from.
    void reopen(app::Connection* connection);

    /// Forgets a connection: workspace row, keyring entry, and the object
    /// itself. Callers close its tabs first, on `removing`.
    void forget(app::Connection* connection);

    /// The password held in memory for a configuration, if any. Only the
    /// in-memory one: the keyring is read asynchronously, and blocking on it
    /// here would freeze the interface on a locked keyring.
    [[nodiscard]] static QString rememberedPassword(const db::ConnectionConfig& config);

    /// Finds the password a new session of this configuration should use, the
    /// way reopening a connection does: memory, then the keyring -- read
    /// asynchronously -- then a prompt for a connection that keeps nothing.
    /// `then` runs once, on `context`'s thread, unless `context` is destroyed
    /// first. An empty password still lets libpq try .pgpass or peer
    /// authentication.
    void withPassword(const db::ConnectionConfig& config,
                      QObject* context,
                      std::function<void(const QString&)> then);

    /// Stores a password wherever the configuration's policy says it belongs,
    /// and removes it from wherever the policy says it does not -- also when
    /// `password` is empty.
    static void remember(const db::ConnectionConfig& config, const QString& password);

signals:
    /// A connection was created and is about to be opened. The window wires
    /// the sidebar, the catalog and the tabs. `userInitiated` distinguishes a
    /// connection the user just asked for -- whose failure deserves a dialog
    /// -- from one restored at startup, whose failure belongs in the status
    /// bar rather than in front of an interface the user has not seen yet.
    void added(app::Connection* connection, bool userInitiated);

    /// A connection is about to be destroyed. Listeners must drop every
    /// pointer to it now: tabs, tree rows, cached catalogs.
    void removing(app::Connection* connection);

    /// Something worth saying in the status bar, without this class knowing
    /// there is one.
    void message(const QString& text);

private:
    [[nodiscard]] QString askForPassword(const db::ConnectionConfig& config);
    /// A keyring that did not do what it was asked has to be mentioned: the
    /// user believes a password is saved, or believes that it is gone.
    void onSecretStored(const QString& connectionId, const app::SecretResult& result);
    void onSecretCleared(const QString& connectionId, const app::SecretResult& result);
    void report(const QString& title, const QString& text, const QString& detail);
    [[nodiscard]] QString nameOf(const QString& connectionId) const;

    app::WorkspaceStore& m_workspace;
    QWidget& m_parent;
    std::vector<app::Connection*> m_connections;
    bool m_workspaceUsable = false;
};

} // namespace bazashi::ui
