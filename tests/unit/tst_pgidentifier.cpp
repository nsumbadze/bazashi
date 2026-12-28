// SPDX-License-Identifier: GPL-3.0-or-later
//
// Identifiers are quoted into the text and values are bound, never the other
// way round. A table name is attacker-controlled the moment anyone
// connects to a database they did not create.

#include <QRegularExpression>
#include <QSet>
#include <QTest>

#include "db/pg/PgIdentifier.h"
#include "db/pg/PgIntrospect.h"
#include "support/TestSupport.h"

using namespace bazashi;
using namespace bazashi::db::pg;

class TestPgIdentifier : public QObject {
    Q_OBJECT

private slots:
    void identifiersAreAlwaysQuoted();
    void doubleQuotesInIdentifiersAreDoubled();
    void qualifiedNamesQuoteBothParts();
    void catalogQueriesBindTheirNames();
    void noCatalogQueryHasABackslashInALiteral();
    void catalogQueriesCallOnlyTheServersOwnFunctions();
    void everyListedRelationKindHasALabel();
};

void TestPgIdentifier::identifiersAreAlwaysQuoted() {
    // Unconditional quoting removes the question of which names need it, and
    // makes a reserved word behave like any other name.
    QCOMPARE(quoteIdentifier(QStringLiteral("customer")), QStringLiteral("\"customer\""));
    QCOMPARE(quoteIdentifier(QStringLiteral("select")), QStringLiteral("\"select\""));
    QCOMPARE(quoteIdentifier(QStringLiteral("Mixed Case")), QStringLiteral("\"Mixed Case\""));
}

void TestPgIdentifier::doubleQuotesInIdentifiersAreDoubled() {
    QCOMPARE(quoteIdentifier(QStringLiteral("od\"d")), QStringLiteral("\"od\"\"d\""));
}

void TestPgIdentifier::qualifiedNamesQuoteBothParts() {
    QCOMPARE(qualifiedName(QStringLiteral("app"), QStringLiteral("Mixed Case Table")),
             QStringLiteral("\"app\".\"Mixed Case Table\""));
}

void TestPgIdentifier::catalogQueriesBindTheirNames() {
    // Quoted into the text, a name is only as safe as our guess at how this
    // server reads a literal, and standard_conforming_strings can be off for
    // one role. Bound, there is no literal.
    const QString schema = QStringLiteral("a\\'p");
    const QString relation = QStringLiteral("t'; DROP TABLE x; --");
    const QList<std::optional<QByteArray>> both = {schema.toUtf8(), relation.toUtf8()};
    for (const db::BoundStatement& query : {introspect::columnsQuery(schema, relation),
                                            introspect::indexesQuery(schema, relation),
                                            introspect::constraintsQuery(schema, relation),
                                            introspect::tableDefinitionQuery(schema, relation),
                                            introspect::foreignKeysQuery(schema, relation)}) {
        QCOMPARE(query.parameters, both);
        QVERIFY(query.sql.contains(QStringLiteral("n.nspname = $1")));
        QVERIFY(query.sql.contains(QStringLiteral("c.relname = $2")));
        QVERIFY(!query.sql.contains(QStringLiteral("DROP TABLE")));
    }
    const db::BoundStatement relations = introspect::relationsQuery(schema, false);
    QCOMPARE(relations.parameters, QList<std::optional<QByteArray>>{schema.toUtf8()});
    QVERIFY(relations.sql.contains(QStringLiteral("n.nspname = $1")));
    const db::BoundStatement completion = introspect::completionQuery({schema, relation}, false);
    QCOMPARE(completion.parameters, both);
    QVERIFY(completion.sql.contains(QStringLiteral("IN ($1, $2)")));
}

void TestPgIdentifier::noCatalogQueryHasABackslashInALiteral() {
    for (const QString& query : {introspect::schemasQuery(false),
                                 introspect::completionQuery({}, false).sql,
                                 introspect::databasesQuery(false)}) {
        QVERIFY2(!query.contains(QLatin1Char('\\')), qPrintable(query));
    }
}

void TestPgIdentifier::catalogQueriesCallOnlyTheServersOwnFunctions() {
    // An unqualified call is resolved through the search_path, where anyone
    // who can create a function can put a better match than the server's own.
    const QString schema = QStringLiteral("app");
    const QString relation = QStringLiteral("orders");
    const QStringList queries = {introspect::databasesQuery(true),
                                 introspect::schemasQuery(false),
                                 introspect::schemasQuery(true),
                                 introspect::relationsQuery(schema, true).sql,
                                 introspect::columnsQuery(schema, relation).sql,
                                 introspect::completionQuery({schema}, false).sql,
                                 introspect::completionQuery({}, false).sql,
                                 introspect::indexesQuery(schema, relation).sql,
                                 introspect::constraintsQuery(schema, relation).sql,
                                 introspect::tableDefinitionQuery(schema, relation).sql,
                                 introspect::foreignKeysQuery(schema, relation).sql,
                                 introspect::resultTypesQuery(),
                                 introspect::resultKeysQuery(),
                                 introspect::blockersQuery()};

    // Words the grammar itself follows with a parenthesis. None is looked up.
    const QSet<QString> syntax = {QStringLiteral("and"),
                                  QStringLiteral("any"),
                                  QStringLiteral("coalesce"),
                                  QStringLiteral("exists"),
                                  QStringLiteral("extract"),
                                  QStringLiteral("from"),
                                  QStringLiteral("in"),
                                  QStringLiteral("k"), // a column alias list
                                  QStringLiteral("t"), // and another
                                  QStringLiteral("lateral"),
                                  QStringLiteral("not")};
    static const QRegularExpression comment(QStringLiteral("--[^\\n]*"));
    static const QRegularExpression literal(QStringLiteral("'[^']*'"));
    static const QRegularExpression call(QStringLiteral("([\\w.\"]+)\\s*\\("));
    static const QRegularExpression cast(QStringLiteral("::\\s*([\\w.]+)"));

    int calls = 0;
    for (const QString& query : queries) {
        QString code = query;
        code.remove(comment);
        code.replace(literal, QStringLiteral("''"));
        for (auto it = call.globalMatch(code); it.hasNext();) {
            const QString name = it.next().captured(1);
            if (syntax.contains(name.toLower())) {
                continue;
            }
            ++calls;
            QVERIFY2(name.startsWith(QStringLiteral("pg_catalog.")), qPrintable(name));
        }
        for (auto it = cast.globalMatch(code); it.hasNext();) {
            const QString type = it.next().captured(1);
            QVERIFY2(type.startsWith(QStringLiteral("pg_catalog.")), qPrintable(type));
        }
    }
    // The scan has to have seen something for its silence to mean anything.
    QVERIFY(calls > 30);

    // Qualifying this one would break it: the server knows the two-array form
    // of unnest only by its bare name.
    static const QRegularExpression pairedUnnest(QStringLiteral("unnest\\([^)]*,"));
    QVERIFY(!introspect::foreignKeysQuery(schema, relation).sql.contains(pairedUnnest));
}

void TestPgIdentifier::everyListedRelationKindHasALabel() {
    // The five kinds the MVP boundary claims to list must all be named; an
    // unknown kind must not be silently mislabelled as a table.
    QCOMPARE(introspect::relationKindLabel(QChar(u'r')), QStringLiteral("table"));
    QCOMPARE(introspect::relationKindLabel(QChar(u'p')), QStringLiteral("partitioned table"));
    QCOMPARE(introspect::relationKindLabel(QChar(u'v')), QStringLiteral("view"));
    QCOMPARE(introspect::relationKindLabel(QChar(u'm')), QStringLiteral("materialized view"));
    QCOMPARE(introspect::relationKindLabel(QChar(u'f')), QStringLiteral("foreign table"));

    const QString unknown = introspect::relationKindLabel(QChar(u'z'));
    QVERIFY(!unknown.contains(QStringLiteral("table")));
    QVERIFY(unknown.contains(QLatin1Char('z')));
}

QTEST_GUILESS_MAIN(TestPgIdentifier)
#include "tst_pgidentifier.moc"
