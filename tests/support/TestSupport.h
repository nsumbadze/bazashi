// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QTemporaryDir>

#include <cstdio>
#include <memory>
#include <optional>

namespace bazashi::test {

/// Redirects XDG_CONFIG_HOME and XDG_DATA_HOME into a temporary directory for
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
