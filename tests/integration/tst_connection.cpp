// SPDX-License-Identifier: GPL-3.0-or-later
//
// The connection layer: two sessions on pool threads, queueing that is visible
// rather than hidden, and cancellation that distinguishes "running" from
// "not yet sent".

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include "PgTestFixture.h"
#include "app/ColumnFacts.h"
#include "app/Connection.h"
#include "app/DbIoPool.h"
#include "core/sql/Splitter.h"
#include "support/TestSupport.h"

using namespace bazashi;

namespace {

core::QuerySourceSpan wholeBuffer(const QString& sql) {
    core::QuerySourceSpan span;
    span.submittedText = sql;
    span.editorLengthUtf16 = static_cast<int>(sql.size());
    return span;
}

} // namespace

class TestConnection : public QObject {
    Q_OBJECT

private slots:
    void init();

    void poolIsBoundedAndAtLeastOne();
    void opensBothSessionsBeforeReportingReady();
    void sessionsRunOnPoolThreadsNotTheGuiThread();
    void metadataQueriesDoNotWaitBehindUserQueries();
    void asecondStatementIsReportedAsQueuedNotHung();
    void cancellingAQueuedStatementNeverReachesTheServer();
    void openFailureIsReportedOnce();
    void connectDeadlineFiresOnAPoolThread();
    void concurrentCatalogQueriesQueueRatherThanCollide();
    void boundParametersReachTheServerAsValues();
    void aTextFilterWorksWithoutStandardConformingStrings();
    void aDroppedLinkIsAnnouncedRatherThanDiscovered();
    void resultColumnsAreDescribedFromTheCatalog();

private:
    std::unique_ptr<app::Connection> makeConnection(bool readOnly = false);
};

std::unique_ptr<app::Connection> TestConnection::makeConnection(bool readOnly) {
    db::ConnectionConfig config = test::configFromDsn();
    config.readOnly = readOnly;
    return std::make_unique<app::Connection>(config);
}

void TestConnection::init() {
    // Qt warnings here are thread-affinity and object-lifetime problems, which
    // is exactly the class of bug this layer can introduce -- a silently
    // ignored "Timers cannot be started from another thread" once meant the
    // connect deadline never fired at all.
    //
    // Set per test function, not in initTestCase: Qt resets the policy at the
    // end of every test function, so doing it once would only guard the first.
    // The pattern form, not the zero-argument overload: that one arrived in
    // Qt 6.8 and this project supports 6.4. It also scopes the check to the
    // warnings that matter here -- thread affinity and object lifetime.
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
}

void TestConnection::poolIsBoundedAndAtLeastOne() {
    // Two per connection would mean forty threads for twenty connections, for
    // I/O that is already non-blocking. And hardware_concurrency() may return 0.
    const int count = app::DbIoPool::shared().threadCount();
    QVERIFY2(count >= 1, "the pool must never be empty");
    QVERIFY2(count <= 4, qPrintable(QStringLiteral("pool has %1 threads").arg(count)));
}

void TestConnection::opensBothSessionsBeforeReportingReady() {
    // Reporting ready after the first session would let the sidebar start
    // catalog queries against a metadata session still mid-handshake.
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    QSignalSpy failed(connection.get(), &app::Connection::openFailed);

    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));
    QCOMPARE(failed.count(), 0);
    QVERIFY(connection->isOpen());
    QVERIFY(connection->capabilities().serverVersionNum >= 130000);
}

void TestConnection::sessionsRunOnPoolThreadsNotTheGuiThread() {
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    // Ask the server which backend answered, from both sessions, and confirm
    // they are different connections rather than one shared socket.
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);

    QString queryPid;
    QString metadataPid;
    QObject::connect(connection.get(),
                     &app::Connection::rowsChunk,
                     this,
                     [&](quint64, const db::ResultChunkPtr& chunk) {
                         const QString value = chunk->value(0, 0).text;
                         if (queryPid.isEmpty()) {
                             queryPid = value;
                         } else {
                             metadataPid = value;
                         }
                     });

    const QString sql = QStringLiteral("SELECT pg_backend_pid()");
    connection->execute(sql, wholeBuffer(sql));
    QVERIFY(test::waitForCount(finished, 1, 15000));
    connection->executeMetadata(sql);
    QVERIFY(test::waitForCount(finished, 2, 15000));

    QVERIFY(!queryPid.isEmpty());
    QVERIFY(!metadataPid.isEmpty());
    QVERIFY2(queryPid != metadataPid,
             "the query and metadata sessions must be separate server connections");
}

void TestConnection::metadataQueriesDoNotWaitBehindUserQueries() {
    // The point of the second session. Expanding a schema while a report runs
    // is the single most common way a database client feels broken.
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    const QString slow = QStringLiteral("SELECT pg_sleep(3)");
    const quint64 slowId = connection->execute(slow, wholeBuffer(slow));

    QElapsedTimer elapsed;
    elapsed.start();

    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    connection->executeMetadata(QStringLiteral("SELECT count(*) FROM pg_namespace"));
    QVERIFY2(test::waitForCount(finished, 1, 2500),
             "the metadata query waited behind the user query");
    QVERIFY2(elapsed.elapsed() < 2500,
             qPrintable(QStringLiteral("metadata query took %1 ms").arg(elapsed.elapsed())));

    connection->cancel(slowId);
    QVERIFY(test::waitForCount(finished, 2, 15000));
}

void TestConnection::asecondStatementIsReportedAsQueuedNotHung() {
    // Two tabs on one connection serialize. The UI has to be told, or the
    // second tab just looks frozen.
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    QSignalSpy queued(connection.get(), &app::Connection::executionQueued);
    QSignalSpy started(connection.get(), &app::Connection::executionStarted);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);

    const QString slow = QStringLiteral("SELECT pg_sleep(1)");
    const quint64 first = connection->execute(slow, wholeBuffer(slow));
    const QString quick = QStringLiteral("SELECT 1");
    const quint64 second = connection->execute(quick, wholeBuffer(quick));

    QCOMPARE(queued.count(), 1);
    QCOMPARE(queued.at(0).at(0).toULongLong(), second);
    QCOMPARE(queued.at(0).at(1).toInt(), 1); // 1-based: "one ahead of you"

    QVERIFY(test::waitForCount(finished, 2, 20000));
    // Order is preserved: the queued statement runs after the one it waited for.
    QCOMPARE(finished.at(0).at(0).toULongLong(), first);
    QCOMPARE(finished.at(1).at(0).toULongLong(), second);
    QCOMPARE(started.count(), 2);
}

void TestConnection::cancellingAQueuedStatementNeverReachesTheServer() {
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);

    const QString slow = QStringLiteral("SELECT pg_sleep(2)");
    const quint64 running = connection->execute(slow, wholeBuffer(slow));

    // A statement the server has never seen. Cancelling it means dropping it,
    // not asking PostgreSQL to cancel something it has no record of.
    const QString doomed = QStringLiteral("SELECT 'never runs'");
    const quint64 queuedId = connection->execute(doomed, wholeBuffer(doomed));
    QCOMPARE(connection->queuedCount(), 1);

    connection->cancel(queuedId);
    QCOMPARE(connection->queuedCount(), 0);

    QVERIFY(test::waitForCount(finished, 1, 5000));
    QCOMPARE(finished.at(0).at(0).toULongLong(), queuedId);
    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();
    QCOMPARE(summary.state, db::ResultState::Cancelled);
    QVERIFY(summary.error.message().contains(QStringLiteral("queue")));

    connection->cancel(running);
    QVERIFY(test::waitForCount(finished, 2, 15000));
}

void TestConnection::openFailureIsReportedOnce() {
    // Both sessions fail, but the user has one problem, not two.
    db::ConnectionConfig config = test::configFromDsn();
    config.port = 1;
    auto connection = std::make_unique<app::Connection>(config);

    QSignalSpy failed(connection.get(), &app::Connection::openFailed);
    connection->open(test::passwordFromDsn());

    QVERIFY(test::waitForCount(failed, 1, 15000));
    QTest::qWait(400);
    QCOMPARE(failed.count(), 1);
    QVERIFY(!connection->isOpen());
}

void TestConnection::connectDeadlineFiresOnAPoolThread() {
    // The regression guard for the bug above: on the GUI thread the deadline
    // worked, and only on a pool thread did it silently stop working. A server
    // that accepts the socket and then says nothing is what makes it visible.
    test::SilentTcpServer silent;
    QVERIFY(silent.isListening());

    db::ConnectionConfig config = test::configFromDsn();
    config.host = QStringLiteral("127.0.0.1");
    config.port = silent.port();
    config.connectTimeout = std::chrono::milliseconds(500);

    auto connection = std::make_unique<app::Connection>(config);
    QSignalSpy failed(connection.get(), &app::Connection::openFailed);

    QElapsedTimer elapsed;
    elapsed.start();
    connection->open(test::passwordFromDsn());

    QVERIFY2(test::waitForCount(failed, 1, 6000), "the connect deadline never fired");
    QVERIFY2(elapsed.elapsed() < 5000,
             qPrintable(QStringLiteral("took %1 ms").arg(elapsed.elapsed())));

    const auto error = failed.at(0).at(0).value<core::Error>();
    QVERIFY2(error.message().contains(QStringLiteral("timed out")), qPrintable(error.message()));
}

void TestConnection::concurrentCatalogQueriesQueueRatherThanCollide() {
    // Expanding three schemas in quick succession is three clicks, and each is
    // reasonable. Before these were queued, the second and third came back as
    // "the connection is busy with another statement" and the sidebar showed
    // an error where a schema should have been.
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);

    QList<quint64> ids;
    ids.append(connection->requestSchemas());
    ids.append(connection->requestRelations(QStringLiteral("app")));
    ids.append(connection->requestRelations(QStringLiteral("public")));
    ids.append(connection->requestColumns(QStringLiteral("app"), QStringLiteral("customer")));

    QVERIFY(test::waitForCount(finished, ids.size(), 20000));

    for (const QList<QVariant>& call : finished) {
        const auto summary = call.at(1).value<db::CommandSummary>();
        QVERIFY2(!summary.error.isError(), qPrintable(summary.error.toDisplayString()));
    }

    // And every one of them was answered, not merely not-failed.
    QSet<quint64> answered;
    for (const QList<QVariant>& call : finished) {
        answered.insert(call.at(0).value<quint64>());
    }
    for (const quint64 id : ids) {
        QVERIFY2(answered.contains(id), qPrintable(QStringLiteral("id %1 never finished").arg(id)));
    }
}

void TestConnection::boundParametersReachTheServerAsValues() {
    // The composition is unit-tested; this checks the other half -- that the
    // values actually travel as parameters and come back intact, including a
    // value that would be SQL if it were pasted into the statement.
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    QString received;
    QObject::connect(connection.get(),
                     &app::Connection::rowsChunk,
                     this,
                     [&received](quint64, const db::ResultChunkPtr& chunk) {
                         received = chunk->value(0, 0).text;
                     });

    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);

    const QString hostile = QStringLiteral("x'; DROP TABLE app.customer; --");
    const QString sql = QStringLiteral("SELECT $1::text");
    connection->executeBound(sql, {hostile.toUtf8()});
    QVERIFY(test::waitForCount(finished, 1, 15000));

    const auto summary = finished.at(0).at(1).value<db::CommandSummary>();
    QVERIFY2(!summary.error.isError(), qPrintable(summary.error.toDisplayString()));
    QCOMPARE(received, hostile);

    // And the table it names is still there.
    connection->execute(QStringLiteral("SELECT count(*) FROM app.customer"),
                        wholeBuffer(QStringLiteral("SELECT count(*) FROM app.customer")));
    QVERIFY(test::waitForCount(finished, 2, 15000));
    QVERIFY(!finished.at(1).at(1).value<db::CommandSummary>().error.isError());
}

void TestConnection::aTextFilterWorksWithoutStandardConformingStrings() {
    // With it off, a backslash before the closing quote of a literal is an
    // escape, and `ESCAPE '\\'` never ends.
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    const quint64 off =
        connection->executeBound(QStringLiteral("SET standard_conforming_strings = off"), {});
    db::TableQuery query;
    query.schema = QStringLiteral("app");
    query.relation = QStringLiteral("customer");
    db::ColumnFilter filter;
    filter.column = QStringLiteral("id");
    filter.op = db::FilterOperator::Contains;
    filter.value = QStringLiteral("1_%!\\'");
    query.filters.append(filter);
    const quint64 page = connection->browsePage(query);
    for (const quint64 id : {off, page}) {
        const int at = test::waitForResult(finished, id);
        QVERIFY(at >= 0);
        const auto summary = finished.at(at).at(1).value<db::CommandSummary>();
        QVERIFY2(!summary.error.isError(), qPrintable(summary.error.toDisplayString()));
    }
}

void TestConnection::aDroppedLinkIsAnnouncedRatherThanDiscovered() {
    // A session that has been torn down still looks usable to anything holding
    // a pointer to it. Before this, the connection kept reporting itself open
    // until the *next* statement failed -- so the sidebar said online, every
    // command stayed enabled, and the user found out by trying something.
    //
    // Named, so that only this test's sessions are killed: the test programs
    // run in parallel against one server.
    const QString name =
        QStringLiteral("bazashi_dropped_link_%1").arg(QCoreApplication::applicationPid());
    db::ConnectionConfig config = test::configFromDsn();
    config.extraParameters.insert(QStringLiteral("application_name"), name);
    auto connection = std::make_unique<app::Connection>(config);
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));
    QVERIFY(connection->isOpen());

    QSignalSpy lost(connection.get(), &app::Connection::connectionLost);
    QSignalSpy closed(connection.get(), &app::Connection::closed);

    // Killed from the server's side, which is what a restart, a network blip
    // or an idle-timeout looks like from here.
    auto killer = std::make_unique<app::Connection>(test::configFromDsn());
    QSignalSpy killerOpened(killer.get(), &app::Connection::opened);
    killer->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(killerOpened, 1, 15000));

    const QString sql = QStringLiteral("SELECT pg_terminate_backend(pid) FROM pg_stat_activity "
                                       "WHERE application_name = '%1'")
                            .arg(name);
    core::QuerySourceSpan span;
    span.submittedText = sql;
    span.editorLengthUtf16 = static_cast<int>(sql.size());
    QSignalSpy killed(killer.get(), &app::Connection::resultFinished);
    const quint64 id = killer->execute(sql, span);
    QVERIFY(test::waitForResult(killed, id) >= 0);

    // Something has to travel over the dead socket for libpq to notice.
    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    const QString probe = QStringLiteral("SELECT 1");
    core::QuerySourceSpan probeSpan;
    probeSpan.submittedText = probe;
    probeSpan.editorLengthUtf16 = static_cast<int>(probe.size());
    connection->execute(probe, probeSpan);

    QVERIFY2(test::waitForCount(lost, 1, 20000), "a dropped link must announce itself");
    QVERIFY2(!closed.isEmpty(), "closed() follows, so listeners need only that one");
    QVERIFY2(!connection->isOpen(), "a connection whose link went away is not open");

    // And not silently reopened: a new session is a new session, and an open
    // transaction would be gone without the user being told.
    QTest::qWait(500);
    QVERIFY(!connection->isOpen());
}
void TestConnection::resultColumnsAreDescribedFromTheCatalog() {
    auto connection = makeConnection();
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));

    QSignalSpy finished(connection.get(), &app::Connection::resultFinished);
    const auto run = [&](const QString& sql) {
        const quint64 id = connection->execute(sql, wholeBuffer(sql));
        const int at = test::waitForResult(finished, id);
        if (at < 0) {
            return false;
        }
        const auto summary = finished.at(at).at(1).value<db::CommandSummary>();
        if (summary.error.isError()) {
            qWarning("%s", qPrintable(summary.error.toDisplayString()));
        }
        return !summary.error.isError();
    };

    QVERIFY(run(QStringLiteral("DROP TABLE IF EXISTS app.facts_child, app.facts_parent")));
    QVERIFY(run(QStringLiteral("CREATE TABLE app.facts_parent (id int PRIMARY KEY)")));
    QVERIFY(run(
        QStringLiteral("CREATE TABLE app.facts_child (id bigint PRIMARY KEY, "
                       "parent_id int REFERENCES app.facts_parent(id), code varchar(32) UNIQUE, "
                       "seen timestamptz, doc jsonb)")));

    // Kept per execution: the lookups below start results of their own.
    QHash<quint64, QList<db::ColumnMeta>> started;
    QObject::connect(connection.get(),
                     &app::Connection::resultStarted,
                     this,
                     [&started](quint64 id, const QList<db::ColumnMeta>& columns) {
                         started.insert(id, columns);
                     });
    const QString select = QStringLiteral("SELECT c.*, 1 + 1 AS two FROM app.facts_child c");
    const quint64 selectId = connection->execute(select, wholeBuffer(select));
    QVERIFY(test::waitForResult(finished, selectId) >= 0);
    const QList<db::ColumnMeta> columns = started.value(selectId);
    QCOMPARE(columns.size(), 6);

    QSignalSpy arrived(connection.get(), &app::Connection::columnFactsArrived);
    QVERIFY(connection->requestColumnFacts(columns));
    // One query for the types, one for the keys of the one table.
    QCOMPARE(connection->columnFactQueryCount(), 2);
    QVERIFY(test::waitForCount(arrived, 2, 15000));

    const QList<app::ColumnFacts> facts = connection->columnFacts(columns);
    QCOMPARE(facts.size(), 6);
    QCOMPARE(facts.at(0).type, QStringLiteral("bigint"));
    QCOMPARE(facts.at(0).key.mark(), app::KeyMark::Primary);
    QCOMPARE(facts.at(1).type, QStringLiteral("integer"));
    QCOMPARE(facts.at(1).key.mark(), app::KeyMark::Foreign);
    QCOMPARE(facts.at(1).key.references, QStringList{QStringLiteral("app.facts_parent(id)")});
    QCOMPARE(facts.at(2).type, QStringLiteral("character varying(32)"));
    QCOMPARE(facts.at(2).key.mark(), app::KeyMark::Unique);
    QCOMPARE(facts.at(3).type, QStringLiteral("timestamp with time zone"));
    QCOMPARE(facts.at(3).key.mark(), app::KeyMark::None);
    QCOMPARE(facts.at(4).type, QStringLiteral("jsonb"));
    QCOMPARE(facts.at(5).type, QStringLiteral("integer"));
    QCOMPARE(facts.at(5).key.mark(), app::KeyMark::None);

    // Asked once: the same columns again send nothing.
    QVERIFY(!connection->requestColumnFacts(columns));
    QCOMPARE(connection->columnFactQueryCount(), 2);

    QVERIFY(run(QStringLiteral("DROP TABLE app.facts_child, app.facts_parent")));
}

BAZASHI_INTEGRATION_MAIN(TestConnection)
#include "tst_connection.moc"
