// SPDX-License-Identifier: GPL-3.0-or-later
//
// Catalog queries are built by string composition, so quoting is load-bearing
// rather than stylistic. A table name is attacker-controlled the moment anyone
// connects to a database they did not create.

#include <QRegularExpression>
#include <QSet>
#include <QTest>

#include "core/sql/Splitter.h"
#include "db/pg/PgIdentifier.h"
#include "db/pg/PgIntrospect.h"
#include "support/TestSupport.h"

using namespace bazashi::db::pg;

class TestPgIdentifier : public QObject {
    Q_OBJECT

private slots:
    void plainValuesAreSimplyQuoted();
    void singleQuotesAreDoubled();
    void backslashesAreDoubledSoTheValueSurvivesEitherStringMode();
    void identifiersAreAlwaysQuoted();
    void doubleQuotesInIdentifiersAreDoubled();
    void qualifiedNamesQuoteBothParts();
    void catalogQueriesEmbedNamesSafely();
    void catalogQueriesCallOnlyTheServersOwnFunctions();
    void everyListedRelationKindHasALabel();
};

void TestPgIdentifier::plainValuesAreSimplyQuoted() {
    QCOMPARE(quoteLiteral(QStringLiteral("public")), QStringLiteral("'public'"));
    QCOMPARE(quoteLiteral(QStringLiteral("")), QStringLiteral("''"));
}

void TestPgIdentifier::singleQuotesAreDoubled() {
    QCOMPARE(quoteLiteral(QStringLiteral("o'brien")), QStringLiteral("'o''brien'"));
    // The shape of an injection attempt: the literal must not end early.
    QCOMPARE(quoteLiteral(QStringLiteral("x'; DROP TABLE t; --")),
             QStringLiteral("'x''; DROP TABLE t; --'"));
}

void TestPgIdentifier::backslashesAreDoubledSoTheValueSurvivesEitherStringMode() {
    // A backslash is only special in an E'' literal, which this never produces
    // -- but doubling keeps the value identical whichever way
    // standard_conforming_strings is set.
    QCOMPARE(quoteLiteral(QStringLiteral("a\\b")), QStringLiteral("'a\\\\b'"));
}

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

void TestPgIdentifier::catalogQueriesEmbedNamesSafely() {
    const QString query =
        introspect::columnsQuery(QStringLiteral("ap'p"), QStringLiteral("t'; DROP TABLE x; --"));

    QVERIFY(query.contains(QStringLiteral("'ap''p'")));
    QVERIFY(query.contains(QStringLiteral("'t''; DROP TABLE x; --'")));

    // The check that actually means something: run the composed query through
    // the project's own SQL lexer. If the quoting had failed, the injected
    // semicolon would end the statement and the splitter would report two.
    // Grepping for the injected text would not prove anything -- it appears in
    // the *correctly* quoted output too.
    QCOMPARE(bazashi::core::sql::split(query).size(), 1U);
}

void TestPgIdentifier::catalogQueriesCallOnlyTheServersOwnFunctions() {
    // An unqualified call is resolved through the search_path, where anyone
    // who can create a function can put a better match than the server's own.
    const QString schema = QStringLiteral("app");
    const QString relation = QStringLiteral("orders");
    const QStringList queries = {introspect::databasesQuery(true),
                                 introspect::schemasQuery(false),
                                 introspect::schemasQuery(true),
                                 introspect::relationsQuery(schema, true),
                                 introspect::columnsQuery(schema, relation),
                                 introspect::completionQuery({schema}, false),
                                 introspect::completionQuery({}, false),
                                 introspect::indexesQuery(schema, relation),
                                 introspect::constraintsQuery(schema, relation),
                                 introspect::tableDefinitionQuery(schema, relation),
                                 introspect::foreignKeysQuery(schema, relation),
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
    QVERIFY(!introspect::foreignKeysQuery(schema, relation).contains(pairedUnnest));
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
