// SPDX-License-Identifier: GPL-3.0-or-later
//
// The harness smoke test. It deliberately uses libpq directly rather than any
// bazashi abstraction, because its job is to prove the plumbing -- container,
// environment variable, ctest label, link line, reachable server -- is sound
// before the code that depends on all of it exists.

#include <QCoreApplication>
#include <QDir>
#include <QScopeGuard>
#include <QTest>

#include <libpq-fe.h>

#include "support/TestSupport.h"

class TestHarness : public QObject {
    Q_OBJECT

private slots:
    void serverIsReachable();
    void seedSchemaIsPresent();
    void libpqFeatureMacrosMatchBuildConfiguration();
    void isolatedHomeRedirectsXdgPaths();
};

void TestHarness::serverIsReachable() {
    const QByteArray dsn = bazashi::test::postgresDsn().toUtf8();
    const PGPing ping = PQping(dsn.constData());
    QCOMPARE(ping, PQPING_OK);
}

void TestHarness::seedSchemaIsPresent() {
    const QByteArray dsn = bazashi::test::postgresDsn().toUtf8();

    // A raw blocking connection is acceptable here and nowhere else in the
    // project: this test exists to check the fixture, not to exercise the
    // reactor.
    PGconn* conn = PQconnectdb(dsn.constData());
    QVERIFY(conn != nullptr);
    const auto cleanup = qScopeGuard([conn] { PQfinish(conn); });

    QVERIFY2(PQstatus(conn) == CONNECTION_OK, PQerrorMessage(conn));

    // All five relation kinds the v0.1 introspection code claims to list must
    // exist in the fixture, or the introspection tests would be vacuous.
    PGresult* result = PQexec(conn,
                              "SELECT c.relkind, count(*)"
                              "  FROM pg_class c"
                              "  JOIN pg_namespace n ON n.oid = c.relnamespace"
                              " WHERE n.nspname IN ('app', 'reporting')"
                              "   AND c.relkind IN ('r', 'p', 'v', 'm', 'f')"
                              " GROUP BY c.relkind");
    QVERIFY(result != nullptr);
    const auto clearResult = qScopeGuard([result] { PQclear(result); });

    QVERIFY2(PQresultStatus(result) == PGRES_TUPLES_OK, PQresultErrorMessage(result));
    QCOMPARE(PQntuples(result), 5);
}

void TestHarness::libpqFeatureMacrosMatchBuildConfiguration() {
    // FindLibpq.cmake detects these by reading libpq-fe.h. If CMake and the
    // compiler ever disagree about which libpq is in play, the fallback paths
    // would be selected inconsistently -- so assert they agree.
#ifdef LIBPQ_HAS_ASYNC_CANCEL
    QVERIFY(BAZASHI_LIBPQ_ASYNC_CANCEL == 1);
#else
    QVERIFY(BAZASHI_LIBPQ_ASYNC_CANCEL == 0);
#endif

#ifdef LIBPQ_HAS_CHUNK_MODE
    QVERIFY(BAZASHI_LIBPQ_CHUNK_MODE == 1);
#else
    QVERIFY(BAZASHI_LIBPQ_CHUNK_MODE == 0);
#endif
}

void TestHarness::isolatedHomeRedirectsXdgPaths() {
    // The integration main constructs an IsolatedHome before anything else.
    // If this ever regresses, tests would start writing into the developer's
    // real configuration directory.
    const QString configHome = qEnvironmentVariable("XDG_CONFIG_HOME");
    QVERIFY(!configHome.isEmpty());
    QVERIFY(!configHome.startsWith(QDir::homePath() + QStringLiteral("/.config")));
}

BAZASHI_INTEGRATION_MAIN(TestHarness)
#include "tst_harness.moc"
