// SPDX-License-Identifier: GPL-3.0-or-later
#include "support/TestSupport.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTest>

namespace bazashi::test {
namespace {

std::optional<QString> takeEnv(const char* name) {
    if (!qEnvironmentVariableIsSet(name)) {
        return std::nullopt;
    }
    return qEnvironmentVariable(name);
}

void restoreEnv(const char* name, const std::optional<QString>& value) {
    if (value.has_value()) {
        qputenv(name, value->toUtf8());
    } else {
        qunsetenv(name);
    }
}

} // namespace

IsolatedHome::IsolatedHome()
    : m_dir(std::make_unique<QTemporaryDir>()),
      m_previousConfigHome(takeEnv("XDG_CONFIG_HOME")),
      m_previousDataHome(takeEnv("XDG_DATA_HOME")),
      m_previousStateHome(takeEnv("XDG_STATE_HOME")) {
    if (!m_dir->isValid()) {
        return;
    }

    const QString root = m_dir->path();
    QDir().mkpath(root + QStringLiteral("/config"));
    QDir().mkpath(root + QStringLiteral("/data"));
    QDir().mkpath(root + QStringLiteral("/state"));

    qputenv("XDG_CONFIG_HOME", (root + QStringLiteral("/config")).toUtf8());
    qputenv("XDG_DATA_HOME", (root + QStringLiteral("/data")).toUtf8());
    qputenv("XDG_STATE_HOME", (root + QStringLiteral("/state")).toUtf8());

    // Constructed before QCoreApplication in the test mains, so that nothing
    // has resolved a standard path from the developer's real environment before
    // the redirection is in place.
}

IsolatedHome::~IsolatedHome() {
    restoreEnv("XDG_CONFIG_HOME", m_previousConfigHome);
    restoreEnv("XDG_DATA_HOME", m_previousDataHome);
    restoreEnv("XDG_STATE_HOME", m_previousStateHome);
}

QString IsolatedHome::path() const {
    return m_dir ? m_dir->path() : QString();
}

bool IsolatedHome::isValid() const {
    return m_dir && m_dir->isValid();
}

QString postgresDsn() {
    return qEnvironmentVariable("BAZASHI_TEST_PG_DSN");
}

bool hasPostgres() {
    return !postgresDsn().isEmpty();
}

QString uniqueTestPassword() {
    // 128 bits of randomness, prefixed so a hit in a hexdump is unmistakably
    // ours rather than an unrelated blob of the right shape.
    auto* rng = QRandomGenerator::global();
    return QStringLiteral("bazashi-secret-%1%2")
        .arg(rng->generate64(), 16, 16, QLatin1Char('0'))
        .arg(rng->generate64(), 16, 16, QLatin1Char('0'));
}

bool waitForCount(QSignalSpy& spy, int count, int timeoutMs) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (spy.count() < count) {
        const int remaining = timeoutMs - static_cast<int>(elapsed.elapsed());
        if (remaining <= 0) {
            return false;
        }
        // wait() returning false only means "no signal in this slice"; the loop
        // re-checks the count rather than trusting that return value.
        spy.wait(qMin(remaining, 100));
    }
    return true;
}

} // namespace bazashi::test

// --- SilentTcpServer -------------------------------------------------------

#include <QTcpServer>
#include <QTcpSocket>

namespace bazashi::test {

class SilentTcpServer::Impl : public QObject {
public:
    Impl() {
        // Sockets are kept alive deliberately. Closing them would give the
        // client a clean "connection reset" instead of the stall the test needs.
        QObject::connect(&server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                accepted.push_back(socket);
            }
        });
        server.listen(QHostAddress::LocalHost, 0);
    }

    ~Impl() override {
        for (QTcpSocket* socket : accepted) {
            socket->abort();
        }
        server.close();
    }

    QTcpServer server;
    std::vector<QTcpSocket*> accepted;
};

SilentTcpServer::SilentTcpServer()
    : m_impl(std::make_unique<Impl>()) {}

SilentTcpServer::~SilentTcpServer() = default;

bool SilentTcpServer::isListening() const {
    return m_impl->server.isListening();
}

quint16 SilentTcpServer::port() const {
    return m_impl->server.serverPort();
}

int waitForResult(QSignalSpy& spy, quint64 executionId, int timeoutMs) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < timeoutMs) {
        for (int index = 0; index < spy.size(); ++index) {
            if (spy.at(index).at(0).toULongLong() == executionId) {
                return index;
            }
        }
        QTest::qWait(5);
    }
    return -1;
}

} // namespace bazashi::test
