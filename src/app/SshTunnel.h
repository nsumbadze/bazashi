// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QProcess>
#include <QString>

#include "db/api/ConnectionConfig.h"

namespace bazashi::app {

/// A local port forwarded to the database over SSH.
///
/// `ssh -N -L <local>:<dbhost>:<dbport>` and nothing more exotic: OpenSSH is
/// already installed, already configured, already trusted with the user's keys,
/// and already the thing their `~/.ssh/config` describes. Embedding an SSH
/// implementation would mean owning a second key store and a second host-key
/// database, both of which would disagree with the one they already have.
///
/// **No password is ever passed to ssh.** Authentication is the agent or a key
/// file, and nothing else is offered: an SSH password on a command line is
/// world-readable through `ps`, and one held to type into a prompt is a
/// credential this application has no business storing. `BatchMode=yes` makes
/// ssh fail rather than block on a prompt no one can see.
///
/// **Host key checking is never disabled.** `StrictHostKeyChecking=yes` means
/// an unknown host fails with something the user can read and fix, instead of
/// the tunnel silently accepting whatever answered — which is the difference
/// between a tunnel and a machine-in-the-middle you paid for.
class SshTunnel : public QObject {
    Q_OBJECT

public:
    explicit SshTunnel(QObject* parent = nullptr);
    ~SshTunnel() override;

    /// The arguments a config would run. Exposed so the interface can show
    /// them and a test can check what is *not* in them.
    [[nodiscard]] static QStringList argumentsFor(const db::ConnectionConfig& config,
                                                  quint16 localPort);

    /// A free port on the loopback interface.
    ///
    /// Bound, read and released, so there is a moment before ssh binds it in
    /// which something else could take it. The alternative is asking ssh to
    /// choose, which it will not report back; a failed forward is reported
    /// rather than silently reconnecting somewhere else.
    [[nodiscard]] static quint16 chooseLocalPort();

    /// Starts the forward and waits for the local port to accept. False when
    /// it could not be started at all; `error()` says why.
    [[nodiscard]] bool open(const db::ConnectionConfig& config, int timeoutMs = 15000);
    void close();

    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] quint16 localPort() const noexcept { return m_localPort; }
    [[nodiscard]] QString error() const { return m_error; }

    /// The config rewritten to reach the database through the tunnel.
    [[nodiscard]] static db::ConnectionConfig throughTunnel(const db::ConnectionConfig& config,
                                                            quint16 localPort);

private:
    QProcess* m_process = nullptr;
    quint16 m_localPort = 0;
    QString m_error;
};

} // namespace bazashi::app
