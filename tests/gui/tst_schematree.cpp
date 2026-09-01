// SPDX-License-Identifier: GPL-3.0-or-later
//
// Laziness is asserted by counting catalog queries, not by matching SQL text.
// Pinning the text would make every harmless query improvement a test failure,
// while the property that matters -- nothing is read until it is expanded -- is
// exactly what a count measures.

#include <QAbstractItemModelTester>
#include <QApplication>
#include <QElapsedTimer>
#include <QFont>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include "../integration/PgTestFixture.h"
#include "app/Connection.h"
#include "support/TestSupport.h"
#include "ui/SchemaTreeModel.h"

using namespace bazashi;
using bazashi::ui::SchemaTreeModel;

class TestSchemaTree : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void refreshingForgetsWhatWasLoadedSoItIsFetchedAgain();

    void nothingIsReadUntilANodeIsExpanded();
    void schemasLoadOnExpandingAConnection();
    void allFiveRelationKindsAreListedWithTheirKind();
    void partitionsAreNotListedBesideTheirParent();
    void columnsLoadOnExpandingARelation();
    void columnsAreNotThemselvesExpandable();
    void previewStatementQuotesAwkwardNames();
    void modelSatisfiesTheItemModelContract();
    void aConnectionThatIsNotOpenSaysSoOnItsRow();
    void onlyTheChosenSchemasAreListed();
    void refreshingReloadsTheBranchesThatWereOpen();
    void databasesOnOneServerShareARow();

private:
    /// The connection's own row. Servers group their databases, so the
    /// connection is one level below the root rather than at it.
    [[nodiscard]] QModelIndex connectionIndex() const {
        return m_model->index(0, 0, m_model->index(0, 0));
    }

    /// Expands a node and waits for its children. Not [[nodiscard]]: half the
    /// calls expand a node for its side effect and have no use for the index.
    QModelIndex expandAndWait(const QModelIndex& index, int timeoutMs = 15000);

    std::unique_ptr<app::Connection> m_connection;
    std::unique_ptr<SchemaTreeModel> m_model;
};

void TestSchemaTree::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));

    m_connection = std::make_unique<app::Connection>(test::configFromDsn());
    m_model = std::make_unique<SchemaTreeModel>();

    QSignalSpy opened(m_connection.get(), &app::Connection::opened);
    m_model->addConnection(m_connection.get());
    m_connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));
}

void TestSchemaTree::cleanup() {
    m_model.reset();
    m_connection.reset();
}

void TestSchemaTree::aConnectionThatIsNotOpenSaysSoOnItsRow() {
    const QModelIndex root = connectionIndex();
    QVERIFY(root.isValid());
    QVERIFY2(m_model->data(root, SchemaTreeModel::kDetailRole).toString().isEmpty(),
             "a working connection needs no label saying so");

    // Reconnecting closes and reopens. Without the repaint the row looks
    // exactly as it did before, which is indistinguishable from the command
    // having done nothing at all -- and every command on a closed connection
    // is disabled, so there is nothing else to notice either.
    QSignalSpy changed(m_model.get(), &QAbstractItemModel::dataChanged);
    m_connection->close();
    QVERIFY2(!changed.isEmpty(), "closing a connection must repaint its row");
    QCOMPARE(m_model->data(root, SchemaTreeModel::kDetailRole).toString(),
             QStringLiteral("offline"));

    QSignalSpy opened(m_connection.get(), &app::Connection::opened);
    m_connection->open(test::passwordFromDsn());
    QVERIFY(test::waitForCount(opened, 1, 15000));
    QVERIFY2(m_model->data(root, SchemaTreeModel::kDetailRole).toString().isEmpty(),
             "and reopening must take the label away again");
}

void TestSchemaTree::onlyTheChosenSchemasAreListed() {
    // Without a choice, everything non-system is listed.
    const QModelIndex all = expandAndWait(connectionIndex());
    const int total = m_model->rowCount(all);
    QVERIFY2(total > 1, "the fixture needs more than one schema for this to mean anything");

    db::ConnectionConfig narrowed = m_connection->config();
    narrowed.visibleSchemas = {QStringLiteral("app")};
    m_connection->applyConfig(narrowed);

    // Narrowing is a question about the sidebar, not about the session, so the
    // tree is read again rather than the connection being reopened.
    m_model->refreshConnection(m_connection.get());
    const QModelIndex chosen = expandAndWait(connectionIndex());
    QCOMPARE(m_model->rowCount(chosen), 1);
    QCOMPARE(m_model->data(m_model->index(0, 0, chosen), Qt::DisplayRole).toString(),
             QStringLiteral("app"));

    // And an empty choice means every one of them again, not none -- a picker
    // that could empty the sidebar is one that eventually will.
    narrowed.visibleSchemas.clear();
    m_connection->applyConfig(narrowed);
    m_model->refreshConnection(m_connection.get());
    QCOMPARE(m_model->rowCount(expandAndWait(connectionIndex())), total);
}

void TestSchemaTree::refreshingReloadsTheBranchesThatWereOpen() {
    const QModelIndex database = expandAndWait(connectionIndex());
    QModelIndex schema;
    for (int row = 0; row < m_model->rowCount(database); ++row) {
        const QModelIndex candidate = m_model->index(row, 0, database);
        if (m_model->data(candidate, Qt::DisplayRole).toString() == QStringLiteral("app")) {
            schema = candidate;
            break;
        }
    }
    QVERIFY(schema.isValid());
    expandAndWait(schema);
    const int relations = m_model->rowCount(schema);
    QVERIFY(relations > 0);

    // Nothing is expanded from here on. The view only fetches on expand, and
    // the connection node is already expanded -- so a refresh that merely
    // emptied the tree left the user looking at nothing with no way to get it
    // back short of collapsing the branch by hand.
    m_model->refreshConnection(m_connection.get());

    QElapsedTimer elapsed;
    elapsed.start();
    const auto settled = [this] {
        const QModelIndex root = connectionIndex();
        if (m_model->rowCount(root) == 0) {
            return false;
        }
        for (int row = 0; row < m_model->rowCount(root); ++row) {
            const QModelIndex child = m_model->index(row, 0, root);
            if (m_model->data(child, Qt::DisplayRole).toString() == QStringLiteral("app")) {
                return m_model->rowCount(child) > 0;
            }
        }
        return false;
    };
    while (!settled() && elapsed.elapsed() < 20000) {
        QTest::qWait(10);
    }
    QVERIFY2(settled(), "a refresh must reload the branches that were open");
}

void TestSchemaTree::databasesOnOneServerShareARow() {
    // PostgreSQL cannot switch database on an open connection, so every
    // database the user opens is a connection of its own. Without a row for
    // the server they all sat side by side at the top of the tree as
    // "name \u00b7 database", with nothing saying they were one machine.
    QCOMPARE(m_model->rowCount(), 1);
    QCOMPARE(m_model->rowCount(m_model->index(0, 0)), 1);

    db::ConnectionConfig second = test::configFromDsn();
    second.id = QStringLiteral("second");
    second.name = QStringLiteral("same server, other database");
    second.database = QStringLiteral("postgres");
    app::Connection sameServer(second);
    m_model->addConnection(&sameServer);

    // Same host, port and user: a sibling under the row that is already there.
    QCOMPARE(m_model->rowCount(), 1);
    QCOMPARE(m_model->rowCount(m_model->index(0, 0)), 2);
    // Labelled by database, because the server's name is on the row above and
    // repeating it on every child is noise.
    QCOMPARE(m_model->data(m_model->index(1, 0, m_model->index(0, 0)), Qt::DisplayRole).toString(),
             QStringLiteral("postgres"));

    db::ConnectionConfig elsewhere = test::configFromDsn();
    elsewhere.id = QStringLiteral("elsewhere");
    elsewhere.host = QStringLiteral("192.0.2.1"); // TEST-NET-1, never routable
    app::Connection otherServer(elsewhere);
    m_model->addConnection(&otherServer);
    QCOMPARE(m_model->rowCount(), 2);

    // A server row stands for its databases; commands invoked on it act on the
    // first, which is the connection it was opened as.
    QCOMPARE(m_model->connectionForIndex(m_model->index(0, 0)), m_connection.get());

    // And the last database out takes its server with it.
    m_model->removeConnection(&otherServer);
    QCOMPARE(m_model->rowCount(), 1);
    m_model->removeConnection(&sameServer);
    QCOMPARE(m_model->rowCount(m_model->index(0, 0)), 1);
}

QModelIndex TestSchemaTree::expandAndWait(const QModelIndex& index, int timeoutMs) {
    if (m_model->canFetchMore(index)) {
        m_model->fetchMore(index);
    }
    // Waits for the load to *finish*, not for rows to appear. An empty schema
    // is a legitimate outcome, and waiting for rows would burn the whole
    // timeout on every one of them.
    QElapsedTimer elapsed;
    elapsed.start();
    while ((m_model->canFetchMore(index) || m_model->isLoading(index)) &&
           elapsed.elapsed() < timeoutMs) {
        QTest::qWait(5);
    }
    return index;
}

void TestSchemaTree::nothingIsReadUntilANodeIsExpanded() {
    // A connection with a large schema must not pay for it at connect time.
    QCOMPARE(m_model->catalogQueryCount(), 0);
    QCOMPARE(m_model->rowCount(), 1);

    const QModelIndex database = connectionIndex();
    // The expander is offered before anything is loaded, or there would be
    // nothing to click and nothing would ever load.
    QVERIFY(m_model->hasChildren(database));
    QVERIFY(m_model->canFetchMore(database));
    QCOMPARE(m_model->rowCount(database), 0);
    QCOMPARE(m_model->catalogQueryCount(), 0);
}

void TestSchemaTree::schemasLoadOnExpandingAConnection() {
    const QModelIndex database = expandAndWait(connectionIndex());

    QCOMPARE(m_model->catalogQueryCount(), 1);
    QVERIFY(m_model->rowCount(database) >= 2);

    QStringList names;
    for (int row = 0; row < m_model->rowCount(database); ++row) {
        names << m_model->index(row, 0, database).data().toString();
    }
    QVERIFY2(names.contains(QStringLiteral("app")), qPrintable(names.join(QLatin1Char(','))));
    QVERIFY(names.contains(QStringLiteral("reporting")));
    // System schemas are hidden by default; the sidebar is for the user's data.
    QVERIFY(!names.contains(QStringLiteral("pg_catalog")));

    // Expanding again must not re-query.
    QVERIFY(!m_model->canFetchMore(database));
    QCOMPARE(m_model->catalogQueryCount(), 1);
}

void TestSchemaTree::allFiveRelationKindsAreListedWithTheirKind() {
    const QModelIndex database = expandAndWait(connectionIndex());

    QHash<QChar, int> kinds;
    for (int row = 0; row < m_model->rowCount(database); ++row) {
        const QModelIndex schema = expandAndWait(m_model->index(row, 0, database));
        for (int child = 0; child < m_model->rowCount(schema); ++child) {
            const QModelIndex relation = m_model->index(child, 0, schema);
            kinds[relation.data(SchemaTreeModel::kRelationKindRole).toChar()]++;
        }
    }

    // Every kind the MVP boundary claims to list, actually listed.
    QVERIFY2(kinds.value(QChar(u'r')) > 0, "ordinary tables");
    QVERIFY2(kinds.value(QChar(u'p')) > 0, "partitioned tables");
    QVERIFY2(kinds.value(QChar(u'v')) > 0, "views");
    QVERIFY2(kinds.value(QChar(u'm')) > 0, "materialized views");
    QVERIFY2(kinds.value(QChar(u'f')) > 0, "foreign tables");
}

void TestSchemaTree::partitionsAreNotListedBesideTheirParent() {
    // app.event is partitioned into event_2024 and event_2025. Listing those
    // beside their parent would make a table partitioned by month unreadable.
    const QModelIndex database = expandAndWait(connectionIndex());

    QModelIndex appSchema;
    for (int row = 0; row < m_model->rowCount(database); ++row) {
        const QModelIndex candidate = m_model->index(row, 0, database);
        if (candidate.data().toString() == QLatin1String("app")) {
            appSchema = candidate;
        }
    }
    QVERIFY(appSchema.isValid());
    expandAndWait(appSchema);

    QStringList names;
    for (int row = 0; row < m_model->rowCount(appSchema); ++row) {
        names << m_model->index(row, 0, appSchema).data().toString();
    }

    QVERIFY(names.contains(QStringLiteral("event")));
    QVERIFY2(!names.contains(QStringLiteral("event_2024")),
             qPrintable(names.join(QLatin1Char(','))));
    QVERIFY(!names.contains(QStringLiteral("event_2025")));
}

void TestSchemaTree::columnsLoadOnExpandingARelation() {
    const QModelIndex database = expandAndWait(connectionIndex());

    QModelIndex appSchema;
    for (int row = 0; row < m_model->rowCount(database); ++row) {
        const QModelIndex candidate = m_model->index(row, 0, database);
        if (candidate.data().toString() == QLatin1String("app")) {
            appSchema = candidate;
        }
    }
    expandAndWait(appSchema);

    QModelIndex customer;
    for (int row = 0; row < m_model->rowCount(appSchema); ++row) {
        const QModelIndex candidate = m_model->index(row, 0, appSchema);
        if (candidate.data().toString() == QLatin1String("customer")) {
            customer = candidate;
        }
    }
    QVERIFY(customer.isValid());

    const int before = m_model->catalogQueryCount();
    expandAndWait(customer);
    QCOMPARE(m_model->catalogQueryCount(), before + 1);

    QStringList columns;
    bool sawPrimaryKey = false;
    for (int row = 0; row < m_model->rowCount(customer); ++row) {
        const QModelIndex column = m_model->index(row, 0, customer);
        columns << column.data().toString();
        if (column.data(Qt::FontRole).value<QFont>().bold()) {
            sawPrimaryKey = true;
        }
        if (column.data().toString() == QLatin1String("country")) {
            QVERIFY2(column.data(Qt::ToolTipRole).toString().contains(QStringLiteral("character")),
                     qPrintable(column.data(Qt::ToolTipRole).toString()));
        }
    }

    // Column order is attnum order, which is the order they were declared in.
    QCOMPARE(columns.first(), QStringLiteral("id"));
    QVERIFY(columns.contains(QStringLiteral("email")));
    QVERIFY2(sawPrimaryKey, "the primary key column is shown in bold");
}

void TestSchemaTree::columnsAreNotThemselvesExpandable() {
    const QModelIndex database = expandAndWait(connectionIndex());
    const QModelIndex schema = expandAndWait(m_model->index(0, 0, database));
    const QModelIndex relation = expandAndWait(m_model->index(0, 0, schema));
    QVERIFY(m_model->rowCount(relation) > 0);

    const QModelIndex column = m_model->index(0, 0, relation);
    QVERIFY(!m_model->hasChildren(column));
    QVERIFY(!m_model->canFetchMore(column));
}

void TestSchemaTree::previewStatementQuotesAwkwardNames() {
    const QModelIndex database = expandAndWait(connectionIndex());

    QModelIndex appSchema;
    for (int row = 0; row < m_model->rowCount(database); ++row) {
        const QModelIndex candidate = m_model->index(row, 0, database);
        if (candidate.data().toString() == QLatin1String("app")) {
            appSchema = candidate;
        }
    }
    expandAndWait(appSchema);

    for (int row = 0; row < m_model->rowCount(appSchema); ++row) {
        const QModelIndex relation = m_model->index(row, 0, appSchema);
        if (relation.data().toString() != QLatin1String("Mixed Case Table")) {
            continue;
        }
        const QString sql = m_model->previewStatementFor(relation);
        QVERIFY2(sql.contains(QStringLiteral("\"app\".\"Mixed Case Table\"")), qPrintable(sql));
        // Bounded by default: double-clicking a huge table should show its
        // shape, not try to fetch all of it.
        QVERIFY(sql.contains(QStringLiteral("LIMIT")));
        return;
    }
    QFAIL("the awkwardly named fixture table was not listed");
}

void TestSchemaTree::modelSatisfiesTheItemModelContract() {
    QAbstractItemModelTester tester(m_model.get(),
                                    QAbstractItemModelTester::FailureReportingMode::Fatal);
    const QModelIndex database = expandAndWait(connectionIndex());
    expandAndWait(m_model->index(0, 0, database));
    QVERIFY(m_model->rowCount(database) > 0);
}

void TestSchemaTree::refreshingForgetsWhatWasLoadedSoItIsFetchedAgain() {
    // The tree loads lazily and never re-asks, so a table created since a
    // schema was expanded is invisible until a restart. Refresh is how the
    // user says "look again", and this checks it actually re-queries rather
    // than redrawing what it already had.
    const QModelIndex database = expandAndWait(connectionIndex());
    QVERIFY(m_model->rowCount(database) > 0);
    const int queriesAfterFirstLoad = m_model->catalogQueryCount();

    m_model->refreshConnection(m_connection.get());
    QCOMPARE(m_model->rowCount(database), 0);

    // Expanding it again asks the server again.
    static_cast<void>(expandAndWait(connectionIndex()));
    QVERIFY2(m_model->catalogQueryCount() > queriesAfterFirstLoad,
             "refreshing did not cause a new catalog query");
    QVERIFY(m_model->rowCount(database) > 0);
}

int main(int argc, char** argv) {
    if (!bazashi::test::hasPostgres()) {
        std::fputs("SKIP: BAZASHI_TEST_PG_DSN is not set.\n", stderr);
        return 77;
    }
    bazashi::test::IsolatedHome isolatedHome;
    QApplication app(argc, argv);
    TestSchemaTree testObject;
    return QTest::qExec(&testObject, argc, argv);
}

#include "tst_schematree.moc"
