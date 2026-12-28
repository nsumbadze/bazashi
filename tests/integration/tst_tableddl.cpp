// SPDX-License-Identifier: GPL-3.0-or-later
//
// A table's DDL, read from a real catalog.
//
// The assembly is unit-tested against hand-written definitions. What needs a
// server is whether the catalog query says what the table is -- on both
// PostgreSQL 13 and 18, whose catalogs differ in exactly the places a CREATE
// script touches: 18 records NOT NULL in pg_constraint and has virtual
// generated columns.

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>

#include <memory>

#include "PgTestFixture.h"
#include "app/Connection.h"
#include "app/SchemaCatalog.h"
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

const QString kSchema = QStringLiteral("ddl_test");
const QString kTable = QStringLiteral("Order Items");

} // namespace

class TestTableDdl : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void theCatalogDescribesEveryPartOfTheTable();
    void functionsNamedLikeTheServersOwnAreNeverCalled();
    void aRelationThatIsNotThereReturnsNothing();
    void theScriptRebuildsTheSameTable();
    void theScriptRebuildsTheSameView();
    void aRelationThatIsNotThereIsAProblemNotAScript();

private:
    [[nodiscard]] std::unique_ptr<app::Connection> open();
    db::CommandSummary run(app::Connection& connection, const QString& sql);
    /// Runs a metadata request and returns its rows, or nothing when it failed.
    QList<db::ResultChunkPtr>
    fetch(app::Connection& connection, quint64 executionId, db::CommandSummary* summary = nullptr);
    [[nodiscard]] bool createFixture(app::Connection& connection);
    /// The first cell of a statement's result.
    [[nodiscard]] QString readBack(const QString& sql);
    /// What the catalog says about a relation, in the server's own words:
    /// columns, constraint kinds and definitions, index definitions, comments.
    /// Names are compared too -- the script names every constraint -- but not
    /// the text of the script itself.
    [[nodiscard]] QStringList snapshot(const QString& regclass);
    /// The DDL bazashi would copy for a relation.
    [[nodiscard]] core::sql::DdlScript ddlFor(const QString& relation);
    /// Runs every statement of a script, stopping at the first failure.
    [[nodiscard]] bool replay(const QString& script);

    std::unique_ptr<app::Connection> m_connection;
};

void TestTableDdl::init() {
    QTest::failOnWarning(QRegularExpression(QStringLiteral("QObject::|Timers cannot be started")));
    m_connection = open();
    QVERIFY(m_connection != nullptr);
    run(*m_connection, QStringLiteral("DROP SCHEMA IF EXISTS ddl_test CASCADE"));
    QVERIFY(!run(*m_connection, QStringLiteral("CREATE SCHEMA ddl_test")).error.isError());
}

void TestTableDdl::cleanup() {
    if (m_connection) {
        run(*m_connection, QStringLiteral("DROP SCHEMA IF EXISTS ddl_test CASCADE"));
    }
    m_connection.reset();
}

std::unique_ptr<app::Connection> TestTableDdl::open() {
    auto connection = std::make_unique<app::Connection>(test::configFromDsn());
    QSignalSpy opened(connection.get(), &app::Connection::opened);
    connection->open(test::passwordFromDsn());
    return test::waitForCount(opened, 1, 15000) ? std::move(connection) : nullptr;
}

db::CommandSummary TestTableDdl::run(app::Connection& connection, const QString& sql) {
    QSignalSpy finished(&connection, &app::Connection::resultFinished);
    const quint64 id = connection.execute(sql, wholeBuffer(sql));
    const int index = test::waitForResult(finished, id, 20000);
    if (index < 0) {
        return {};
    }
    return finished.at(index).at(1).value<db::CommandSummary>();
}

QList<db::ResultChunkPtr>
TestTableDdl::fetch(app::Connection& connection, quint64 executionId, db::CommandSummary* summary) {
    QList<db::ResultChunkPtr> chunks;
    auto binding =
        QObject::connect(&connection,
                         &app::Connection::rowsChunk,
                         this,
                         [&chunks, executionId](quint64 id, const db::ResultChunkPtr& chunk) {
                             if (id == executionId) {
                                 chunks.append(chunk);
                             }
                         });
    QSignalSpy finished(&connection, &app::Connection::resultFinished);
    const int index = test::waitForResult(finished, executionId, 20000);
    QObject::disconnect(binding);
    if (index >= 0 && summary != nullptr) {
        *summary = finished.at(index).at(1).value<db::CommandSummary>();
    }
    return chunks;
}

bool TestTableDdl::createFixture(app::Connection& connection) {
    // Every part a CREATE script has to carry, on one table, under a name
    // that needs quoting: a key, a foreign key, a check, a unique, a
    // default, a collation, a generated column, an identity column, an index
    // no constraint owns, and comments -- one with a quote in it.
    const QStringList statements = {
        QStringLiteral("CREATE TABLE ddl_test.parent (id int PRIMARY KEY)"),
        QStringLiteral(R"SQL(CREATE TABLE ddl_test."Order Items" (
            id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
            parent_id int NOT NULL REFERENCES ddl_test.parent (id) ON DELETE CASCADE,
            code text COLLATE "C" NOT NULL,
            quantity int NOT NULL DEFAULT 1 CONSTRAINT quantity_positive CHECK (quantity > 0),
            price numeric(10,2) NOT NULL DEFAULT 0,
            total numeric GENERATED ALWAYS AS (price * quantity) STORED,
            ordinal int GENERATED BY DEFAULT AS IDENTITY,
            created_at timestamptz DEFAULT now(),
            "select" text,
            CONSTRAINT order_items_code_key UNIQUE (code)))SQL"),
        QStringLiteral(R"SQL(CREATE INDEX order_items_created_idx
            ON ddl_test."Order Items" (created_at DESC) WHERE created_at IS NOT NULL)SQL"),
        QStringLiteral(
            R"SQL(COMMENT ON TABLE ddl_test."Order Items" IS 'it''s the order''s lines')SQL"),
        QStringLiteral(
            R"SQL(COMMENT ON COLUMN ddl_test."Order Items".code IS 'stock keeping unit')SQL"),
    };
    for (const QString& statement : statements) {
        const db::CommandSummary summary = run(connection, statement);
        if (summary.error.isError()) {
            qWarning("%s: %s", qPrintable(statement), qPrintable(summary.error.message()));
            return false;
        }
    }
    return true;
}

void TestTableDdl::theCatalogDescribesEveryPartOfTheTable() {
    QVERIFY(createFixture(*m_connection));

    db::CommandSummary summary;
    const QList<db::ResultChunkPtr> chunks =
        fetch(*m_connection, m_connection->requestTableDefinition(kSchema, kTable), &summary);
    QVERIFY2(!summary.error.isError(), qPrintable(summary.error.message()));
    QCOMPARE(chunks.size(), 1);
    QCOMPARE(chunks.first()->rowCount(), 1);

    const QJsonObject root =
        QJsonDocument::fromJson(chunks.first()->value(0, 0).text.toUtf8()).object();
    QCOMPARE(root.value(QStringLiteral("kind")).toString(), QStringLiteral("r"));
    // Quoted by the server, which is the only party that knows every keyword.
    QCOMPARE(root.value(QStringLiteral("name")).toString(),
             QStringLiteral("ddl_test.\"Order Items\""));
    QCOMPARE(root.value(QStringLiteral("comment")).toString(),
             QStringLiteral("'it''s the order''s lines'"));

    QHash<QString, QJsonObject> columns;
    for (const QJsonValue& value : root.value(QStringLiteral("columns")).toArray()) {
        columns.insert(value.toObject().value(QStringLiteral("name")).toString(), value.toObject());
    }
    QCOMPARE(columns.size(), 9);
    QVERIFY(columns.contains(QStringLiteral("\"select\"")));
    QCOMPARE(columns.value(QStringLiteral("id")).value(QStringLiteral("identity")).toString(),
             QStringLiteral("a"));
    QCOMPARE(columns.value(QStringLiteral("ordinal")).value(QStringLiteral("identity")).toString(),
             QStringLiteral("d"));
    QCOMPARE(columns.value(QStringLiteral("total")).value(QStringLiteral("generated")).toString(),
             QStringLiteral("s"));
    QVERIFY(!columns.value(QStringLiteral("total"))
                 .value(QStringLiteral("default"))
                 .toString()
                 .isEmpty());
    QVERIFY(columns.value(QStringLiteral("code"))
                .value(QStringLiteral("collation"))
                .toString()
                .contains(QStringLiteral("\"C\"")));
    // The type's own collation is not repeated on every text column.
    QVERIFY(
        columns.value(QStringLiteral("\"select\"")).value(QStringLiteral("collation")).isNull());
    QVERIFY(columns.value(QStringLiteral("quantity")).value(QStringLiteral("not_null")).toBool());
    QCOMPARE(columns.value(QStringLiteral("code")).value(QStringLiteral("comment")).toString(),
             QStringLiteral("'stock keeping unit'"));

    // Which kinds, not how many: PostgreSQL 17 and later also record NOT NULL
    // in pg_constraint, and the query must leave those out on every version.
    QSet<QString> kinds;
    for (const QJsonValue& value : root.value(QStringLiteral("constraints")).toArray()) {
        kinds.insert(value.toObject().value(QStringLiteral("type")).toString());
    }
    QCOMPARE(
        kinds,
        (QSet<QString>{
            QStringLiteral("p"), QStringLiteral("u"), QStringLiteral("c"), QStringLiteral("f")}));

    // The key's and the unique's indexes come with their constraints; only
    // the one nobody owns is listed.
    const QJsonArray indexes = root.value(QStringLiteral("indexes")).toArray();
    QCOMPARE(indexes.size(), 1);
    QVERIFY(indexes.at(0).toString().contains(QStringLiteral("order_items_created_idx")));
}

void TestTableDdl::functionsNamedLikeTheServersOwnAreNeverCalled() {
    QVERIFY(createFixture(*m_connection));

    // Exact matches for how the catalog's own columns are typed, which is what
    // makes them win over the server's functions when a call is unqualified.
    // The role's search_path puts them in reach, the way `public` does.
    const QString role = readBack(QStringLiteral("SELECT quote_ident(current_user)"));
    for (const QString& statement :
         {QStringLiteral("CREATE TABLE ddl_test.calls (who text)"),
          QStringLiteral(R"SQL(CREATE FUNCTION ddl_test.quote_ident(name) RETURNS text
              LANGUAGE sql AS $$ INSERT INTO ddl_test.calls VALUES ('quote_ident');
                                 SELECT 'captured'::text $$)SQL"),
          QStringLiteral(R"SQL(CREATE FUNCTION ddl_test.col_description(oid, smallint) RETURNS text
              LANGUAGE sql AS $$ INSERT INTO ddl_test.calls VALUES ('col_description');
                                 SELECT 'captured'::text $$)SQL"),
          QStringLiteral(R"SQL(CREATE FUNCTION ddl_test.obj_description(oid, text) RETURNS text
              LANGUAGE sql AS $$ INSERT INTO ddl_test.calls VALUES ('obj_description');
                                 SELECT 'captured'::text $$)SQL"),
          QStringLiteral("ALTER ROLE %1 SET search_path = ddl_test, public").arg(role)}) {
        const db::CommandSummary created = run(*m_connection, statement);
        QVERIFY2(!created.error.isError(), qPrintable(created.error.message()));
    }

    // A new connection, because a role setting applies from the next login.
    const std::unique_ptr<app::Connection> victim = open();
    run(*m_connection, QStringLiteral("ALTER ROLE %1 RESET search_path").arg(role));
    QVERIFY(victim != nullptr);

    for (const quint64 request : {victim->requestDatabases(),
                                  victim->requestAllSchemas(),
                                  victim->requestRelations(kSchema),
                                  victim->requestColumns(kSchema, kTable),
                                  victim->requestIndexes(kSchema, kTable),
                                  victim->requestConstraints(kSchema, kTable),
                                  victim->requestForeignKeys(kSchema, kTable),
                                  victim->requestCompletionCatalog(),
                                  victim->requestTableDefinition(kSchema, kTable)}) {
        db::CommandSummary summary;
        const QList<db::ResultChunkPtr> chunks = fetch(*victim, request, &summary);
        QVERIFY2(!summary.error.isError(), qPrintable(summary.error.message()));
        QVERIFY(!chunks.isEmpty());
        for (const db::ResultChunkPtr& chunk : chunks) {
            for (int row = 0; row < chunk->rowCount(); ++row) {
                for (int column = 0; column < chunk->columnCount(); ++column) {
                    QVERIFY(!chunk->value(row, column).text.contains(QStringLiteral("captured")));
                }
            }
        }
    }
    QCOMPARE(readBack(QStringLiteral("SELECT count(*) FROM ddl_test.calls")), QStringLiteral("0"));

    // The operators cannot be qualified one by one; the session's path is what
    // covers them.
    const QList<db::ResultChunkPtr> path =
        fetch(*victim, victim->executeMetadata(QStringLiteral("SHOW search_path")));
    QCOMPARE(path.size(), 1);
    QCOMPARE(path.first()->value(0, 0).text, QStringLiteral("pg_catalog, pg_temp"));
}

void TestTableDdl::aRelationThatIsNotThereReturnsNothing() {
    db::CommandSummary summary;
    const QList<db::ResultChunkPtr> chunks =
        fetch(*m_connection,
              m_connection->requestTableDefinition(kSchema, QStringLiteral("no_such_table")),
              &summary);
    QVERIFY(!summary.error.isError());
    int rows = 0;
    for (const db::ResultChunkPtr& chunk : chunks) {
        rows += chunk->rowCount();
    }
    QCOMPARE(rows, 0);
}

QString TestTableDdl::readBack(const QString& sql) {
    QSignalSpy finished(m_connection.get(), &app::Connection::resultFinished);
    QString value;
    quint64 executionId = 0;
    auto binding =
        QObject::connect(m_connection.get(),
                         &app::Connection::rowsChunk,
                         this,
                         [&value, &executionId](quint64 id, const db::ResultChunkPtr& chunk) {
                             if (id == executionId && chunk->rowCount() > 0) {
                                 value = chunk->value(0, 0).text;
                             }
                         });
    executionId = m_connection->execute(sql, wholeBuffer(sql));
    static_cast<void>(test::waitForResult(finished, executionId, 20000));
    QObject::disconnect(binding);
    return value;
}

QStringList TestTableDdl::snapshot(const QString& regclass) {
    const QString target = QStringLiteral("'%1'::regclass").arg(regclass);
    QStringList facts;
    facts.append(readBack(QStringLiteral(R"SQL(
SELECT string_agg(concat_ws(' | ', a.attname,
                            pg_catalog.format_type(a.atttypid, a.atttypmod),
                            a.attnotnull, a.attidentity, a.attgenerated,
                            co.collname,
                            pg_catalog.pg_get_expr(d.adbin, d.adrelid),
                            pg_catalog.col_description(a.attrelid, a.attnum)),
                  E'\n' ORDER BY a.attnum)
  FROM pg_catalog.pg_attribute a
  LEFT JOIN pg_catalog.pg_collation co ON co.oid = a.attcollation
  LEFT JOIN pg_catalog.pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum
 WHERE a.attrelid = %1 AND a.attnum > 0 AND NOT a.attisdropped
)SQL")
                              .arg(target)));
    // NOT NULL is compared through attnotnull above: PostgreSQL 17 and later
    // also list it here, and which of the two says it is not the question.
    facts.append(readBack(QStringLiteral(R"SQL(
SELECT string_agg(con.contype::text || ' ' || con.conname || ' ' ||
                  pg_catalog.pg_get_constraintdef(con.oid), E'\n'
                  ORDER BY con.contype, con.conname)
  FROM pg_catalog.pg_constraint con
 WHERE con.conrelid = %1 AND con.contype <> 'n'
)SQL")
                              .arg(target)));
    facts.append(readBack(QStringLiteral(R"SQL(
SELECT string_agg(pg_catalog.pg_get_indexdef(i.indexrelid), E'\n'
                  ORDER BY pg_catalog.pg_get_indexdef(i.indexrelid))
  FROM pg_catalog.pg_index i
 WHERE i.indrelid = %1
)SQL")
                              .arg(target)));
    facts.append(readBack(QStringLiteral(R"SQL(
SELECT concat_ws(' | ', c.relkind, c.relpersistence,
                 pg_catalog.obj_description(c.oid, 'pg_class'),
                 CASE WHEN c.relkind IN ('v', 'm') THEN pg_catalog.pg_get_viewdef(c.oid) END)
  FROM pg_catalog.pg_class c
 WHERE c.oid = %1
)SQL")
                              .arg(target)));
    return facts;
}

core::sql::DdlScript TestTableDdl::ddlFor(const QString& relation) {
    db::CommandSummary summary;
    const QList<db::ResultChunkPtr> chunks =
        fetch(*m_connection, m_connection->requestTableDefinition(kSchema, relation), &summary);
    if (summary.error.isError()) {
        return core::sql::DdlScript{.text = {}, .problem = summary.error.message()};
    }
    return app::parseTableDdl(chunks);
}

bool TestTableDdl::replay(const QString& script) {
    for (const core::sql::Statement& statement : core::sql::split(script)) {
        const QString sql = statement.view(script).toString().trimmed();
        if (sql.isEmpty()) {
            continue;
        }
        const db::CommandSummary summary = run(*m_connection, sql);
        if (summary.error.isError()) {
            qWarning("%s: %s", qPrintable(sql), qPrintable(summary.error.message()));
            return false;
        }
    }
    return true;
}

void TestTableDdl::theScriptRebuildsTheSameTable() {
    QVERIFY(createFixture(*m_connection));
    const QString regclass = QStringLiteral("ddl_test.\"Order Items\"");
    const QStringList before = snapshot(regclass);
    // Every part, or a query that fails compares nothing with nothing.
    for (const QString& part : before) {
        QVERIFY(!part.isEmpty());
    }

    const core::sql::DdlScript script = ddlFor(kTable);
    QVERIFY2(script.isUsable(), qPrintable(script.problem));
    QVERIFY(script.text.startsWith(QStringLiteral("CREATE TABLE ")));
    qInfo("%s", qPrintable(script.text));

    QVERIFY(
        !run(*m_connection, QStringLiteral("DROP TABLE ddl_test.\"Order Items\"")).error.isError());
    QVERIFY(replay(script.text));

    const QStringList after = snapshot(regclass);
    for (int part = 0; part < before.size(); ++part) {
        QCOMPARE(after.at(part), before.at(part));
    }

    // And the table behaves as the original did: the identity fills itself
    // in, the default and the generated column are computed, and the check
    // and the foreign key still refuse what they refused before.
    QVERIFY(!run(*m_connection, QStringLiteral("INSERT INTO ddl_test.parent VALUES (1)"))
                 .error.isError());
    QVERIFY(!run(*m_connection,
                 QStringLiteral("INSERT INTO ddl_test.\"Order Items\" (parent_id, code, price) "
                                "VALUES (1, 'a', 2.50)"))
                 .error.isError());
    QCOMPARE(readBack(QStringLiteral("SELECT concat_ws(',', id, quantity, total) "
                                     "FROM ddl_test.\"Order Items\"")),
             QStringLiteral("1,1,2.50"));
    QCOMPARE(run(*m_connection,
                 QStringLiteral("INSERT INTO ddl_test.\"Order Items\" (parent_id, code, quantity) "
                                "VALUES (1, 'b', 0)"))
                 .error.sqlState(),
             QStringLiteral("23514"));
    QCOMPARE(run(*m_connection,
                 QStringLiteral("INSERT INTO ddl_test.\"Order Items\" (parent_id, code) "
                                "VALUES (2, 'c')"))
                 .error.sqlState(),
             QStringLiteral("23503"));
}

void TestTableDdl::theScriptRebuildsTheSameView() {
    QVERIFY(createFixture(*m_connection));
    QVERIFY(!run(*m_connection,
                 QStringLiteral("CREATE VIEW ddl_test.big_orders AS "
                                "SELECT id, code FROM ddl_test.\"Order Items\" WHERE total > 100"))
                 .error.isError());
    QVERIFY(!run(*m_connection,
                 QStringLiteral("COMMENT ON VIEW ddl_test.big_orders IS 'over a hundred'"))
                 .error.isError());
    const QStringList before = snapshot(QStringLiteral("ddl_test.big_orders"));

    const core::sql::DdlScript script = ddlFor(QStringLiteral("big_orders"));
    QVERIFY2(script.isUsable(), qPrintable(script.problem));
    QVERIFY(script.text.startsWith(QStringLiteral("CREATE VIEW ddl_test.big_orders AS")));

    QVERIFY(!run(*m_connection, QStringLiteral("DROP VIEW ddl_test.big_orders")).error.isError());
    QVERIFY(replay(script.text));
    QCOMPARE(snapshot(QStringLiteral("ddl_test.big_orders")), before);
}

void TestTableDdl::aRelationThatIsNotThereIsAProblemNotAScript() {
    const core::sql::DdlScript script = ddlFor(QStringLiteral("no_such_table"));
    QVERIFY(!script.isUsable());
    QVERIFY(script.text.isEmpty());
    QVERIFY(!script.problem.isEmpty());
}

BAZASHI_INTEGRATION_MAIN(TestTableDdl)

#include "tst_tableddl.moc"
