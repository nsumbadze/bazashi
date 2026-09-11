// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QSignalSpy>
#include <QString>
#include <QTemporaryDir>
#include <QtGlobal>

#include <cstdio>
#include <memory>
#include <optional>
#include <vector>

namespace bazashi::test {

/// Redirects XDG_CONFIG_HOME, XDG_DATA_HOME and XDG_STATE_HOME into a temporary directory for
/// the lifetime of the object, and restores them afterwards.
///
/// This is not politeness. Workspace tests create, migrate, corrupt and delete
/// databases; secret tests store and remove keyring entries. Running any of
/// that against a developer's real state would destroy their connections the
/// first time a test failed halfway through.
class IsolatedHome {
public:
    IsolatedHome();
    ~IsolatedHome();

    IsolatedHome(const IsolatedHome&) = delete;
    IsolatedHome& operator=(const IsolatedHome&) = delete;

    [[nodiscard]] QString path() const;
    [[nodiscard]] bool isValid() const;

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::optional<QString> m_previousConfigHome;
    std::optional<QString> m_previousDataHome;
    std::optional<QString> m_previousStateHome;
};

/// The DSN the integration suite should use, from BAZASHI_TEST_PG_DSN.
/// Empty when unset -- callers skip rather than fail, so `ctest` with no
/// database still passes.
[[nodiscard]] QString postgresDsn();

/// True when integration tests can run at all.
[[nodiscard]] bool hasPostgres();

/// A password that exists only for this process, used by the persistence tests
/// that scan storage for plaintext leaks. Generating it at runtime matters: a
/// fixed literal would also appear in the test source and produce a false
/// positive the moment anyone grepped the tree.
[[nodiscard]] QString uniqueTestPassword();

/// Waits until a spy has at least `count` records.
///
/// QSignalSpy::wait() returns false when the signal was emitted *before* the
/// call, which makes it the wrong tool for anything that may complete
/// synchronously -- and libpq does report some failures synchronously, an
/// unresolvable host being the usual one. Using wait() alone turns "failed
/// immediately, exactly as intended" into a test failure.
[[nodiscard]] bool waitForCount(QSignalSpy& spy, int count, int timeoutMs = 10000);

/// Waits for the resultFinished carrying `executionId`, and returns its index
/// in the spy.
///
/// A connection emits resultFinished for its own catalog queries too -- schema
/// loads, the completion catalog -- so "the first result" is whichever landed
/// first, not the one the test started. Waiting on a count made every test
/// here quietly depend on there being no other traffic.
[[nodiscard]] int waitForResult(QSignalSpy& spy, quint64 executionId, int timeoutMs = 20000);

} // namespace bazashi::test

/// Entry point for an integration test binary.
///
/// Exits with 77 -- ctest's SKIP_RETURN_CODE -- when no database is configured,
/// so a run without Docker shows the suite as *skipped* rather than *passed*.
/// QSKIP alone would not do this: Qt Test still exits 0, and a green tick that
/// actually means "nothing ran" is worse than a red one.
#define BAZASHI_INTEGRATION_MAIN(TestClass)                                                        \
    int main(int argc, char** argv) {                                                              \
        if (!::bazashi::test::hasPostgres()) {                                                     \
            std::fputs("SKIP: BAZASHI_TEST_PG_DSN is not set. "                                    \
                       "Start docker/docker-compose.yml and export it.\n",                         \
                       stderr);                                                                    \
            return 77;                                                                             \
        }                                                                                          \
        ::bazashi::test::IsolatedHome isolatedHome;                                                \
        QCoreApplication app(argc, argv);                                                          \
        TestClass testObject;                                                                      \
        return QTest::qExec(&testObject, argc, argv);                                              \
    }

namespace bazashi::test {

/// A TCP server that accepts connections and then says nothing, ever.
///
/// Connect-timeout behaviour has to be tested against something that reliably
/// stalls. A blackhole IP address depends on the machine's network and firewall
/// and is flaky on CI; a container that is merely slow is not deterministic
/// either. A local socket that completes the TCP handshake and then never
/// speaks PostgreSQL stalls the connection at exactly the point we want to
/// measure, on every machine, every time.
class SilentTcpServer {
public:
    SilentTcpServer();
    ~SilentTcpServer();

    SilentTcpServer(const SilentTcpServer&) = delete;
    SilentTcpServer& operator=(const SilentTcpServer&) = delete;

    [[nodiscard]] bool isListening() const;
    [[nodiscard]] quint16 port() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace bazashi::test
