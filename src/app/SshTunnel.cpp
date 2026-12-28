// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SshTunnel.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>

namespace bazashi::app {

SshTunnel::SshTunnel(QObject* parent)
    : QObject(parent) {}

SshTunnel::~SshTunnel() {
    close();
}

quint16 SshTunnel::chooseLocalPort() {
    QTcpServer probe;
    // Loopback only. A forward bound to every interface would put the database
    // on the network for anyone who can reach this machine.
    if (!probe.listen(QHostAddress::LocalHost, 0)) {
        return 0;
    }
    const quint16 port = probe.serverPort();
    probe.close();
    return port;
}

QStringList SshTunnel::argumentsFor(const db::ConnectionConfig& config, quint16 localPort) {
    QStringList arguments;

    // No shell, no remote command: this process exists to hold a forward open.
    arguments.append(QStringLiteral("-N"));
    arguments.append(QStringLiteral("-T"));

    arguments.append(QStringLiteral("-L"));
    arguments.append(
        QStringLiteral("127.0.0.1:%1:%2:%3").arg(localPort).arg(config.host).arg(config.port));

    arguments.append(QStringLiteral("-p"));
    arguments.append(QString::number(config.sshPort));

    // Never prompt. There is no terminal behind a GUI, so a prompt is a hang
    // with no explanation; failing is something the user can act on.
    arguments.append(QStringLiteral("-o"));
    arguments.append(QStringLiteral("BatchMode=yes"));

    // Never accept an unknown host silently. A tunnel that trusts whatever
    // answers is a machine-in-the-middle the user paid for.
    arguments.append(QStringLiteral("-o"));
    arguments.append(QStringLiteral("StrictHostKeyChecking=yes"));

    // Notice a dead link rather than sitting on a forward that goes nowhere.
    arguments.append(QStringLiteral("-o"));
    arguments.append(QStringLiteral("ServerAliveInterval=15"));
    arguments.append(QStringLiteral("-o"));
    arguments.append(QStringLiteral("ServerAliveCountMax=3"));
    // The forward is the whole point: if it cannot be established, the ssh
    // process must fail rather than connect and sit there uselessly.
    arguments.append(QStringLiteral("-o"));
    arguments.append(QStringLiteral("ExitOnForwardFailure=yes"));

    if (!config.sshKeyFile.isEmpty()) {
        arguments.append(QStringLiteral("-i"));
        arguments.append(config.sshKeyFile);
        // With an explicit key, only that key: otherwise ssh walks the agent
        // and every default identity, which on a server that counts failures
        // is how an account gets locked out.
        arguments.append(QStringLiteral("-o"));
        arguments.append(QStringLiteral("IdentitiesOnly=yes"));
    }

    // Everything after this is the destination, whatever it looks like.
    arguments.append(QStringLiteral("--"));
    arguments.append(config.sshUser.isEmpty()
                         ? config.sshHost
                         : QStringLiteral("%1@%2").arg(config.sshUser, config.sshHost));
    return arguments;
}

db::ConnectionConfig SshTunnel::throughTunnel(const db::ConnectionConfig& config,
                                              quint16 localPort) {
    db::ConnectionConfig tunnelled = config;
    tunnelled.host = QStringLiteral("127.0.0.1");
    tunnelled.port = localPort;
    return tunnelled;
}

bool SshTunnel::open(const db::ConnectionConfig& config, int timeoutMs) {
    close();
    m_error.clear();

    if (config.sshHost.isEmpty()) {
        m_error = QObject::tr("No SSH host was given.");
        return false;
    }
    // The session checks this too, but only once there is a tunnel to use.
    if (const QString invalid = config.validationError(); !invalid.isEmpty()) {
        m_error = invalid;
        return false;
    }

    const QString ssh = QStandardPaths::findExecutable(QStringLiteral("ssh"));
    if (ssh.isEmpty()) {
        m_error = QObject::tr("ssh was not found. Install openssh-client (Debian, Ubuntu) "
                              "or openssh (Arch, Fedora).");
        return false;
    }

    m_localPort = chooseLocalPort();
    if (m_localPort == 0) {
        m_error = QObject::tr("No local port was free for the tunnel.");
        return false;
    }

    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    m_process->start(ssh, argumentsFor(config, m_localPort));
    if (!m_process->waitForStarted(5000)) {
        m_error = QObject::tr("ssh could not be run: %1").arg(m_process->errorString());
        close();
        return false;
    }

    // Waited for by connecting, not by sleeping: ssh reports the forward as
    // ready by accepting on the port, and a fixed delay is either too short on
    // a slow link or wasted on a fast one.
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < timeoutMs) {
        if (m_process->state() == QProcess::NotRunning) {
            // ssh gave up. Its own last words say far more than a timeout:
            // a refused key, an unknown host, a closed port.
            const QString said = QString::fromUtf8(m_process->readAll()).trimmed();
            m_error =
                said.isEmpty() ? QObject::tr("ssh exited before the tunnel was ready.") : said;
            close();
            return false;
        }

        QTcpSocket probe;
        probe.connectToHost(QHostAddress::LocalHost, m_localPort);
        if (probe.waitForConnected(250)) {
            probe.disconnectFromHost();
            return true;
        }
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 50);
    }

    m_error = QObject::tr("The tunnel did not come up within %1 seconds.").arg(timeoutMs / 1000);
    close();
    return false;
}

bool SshTunnel::isOpen() const {
    return m_process != nullptr && m_process->state() == QProcess::Running;
}

void SshTunnel::close() {
    if (m_process == nullptr) {
        return;
    }
    if (m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        if (!m_process->waitForFinished(2000)) {
            m_process->kill();
            m_process->waitForFinished(1000);
        }
    }
    delete m_process;
    m_process = nullptr;
    m_localPort = 0;
}

} // namespace bazashi::app
