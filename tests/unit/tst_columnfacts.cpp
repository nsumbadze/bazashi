// SPDX-License-Identifier: GPL-3.0-or-later
//
// The types and keys a result header shows, parsed from the two catalog
// queries that answer them, and the cache that keeps another page from asking
// again.

#include <QTest>

#include <memory>
#include <optional>

#include "app/ColumnFacts.h"

using namespace bazashi;
using app::ColumnFacts;
using app::KeyMark;

namespace {

/// One chunk from rows of text, with std::nullopt for SQL NULL.
db::ResultChunkPtr chunkOf(int columns, const QList<QList<std::optional<QString>>>& rows) {
    auto chunk = std::make_shared<db::ResultChunk>(columns);
    for (const auto& row : rows) {
        for (const auto& cell : row) {
            if (!cell.has_value()) {
                chunk->appendNull();
                continue;
            }
            const QByteArray bytes = cell->toUtf8();
            chunk->appendValue(bytes.constData(), static_cast<int>(bytes.size()), false);
        }
    }
    return chunk;
}

db::ColumnMeta
column(const QString& name, unsigned int type, int modifier, unsigned int table, int attnum) {
    db::ColumnMeta meta;
    meta.name = name;
    meta.typeOid = type;
    meta.typeModifier = modifier;
    meta.tableOid = table;
    meta.columnAttNum = attnum;
    return meta;
}

const std::nullopt_t null = std::nullopt;

} // namespace

class TestColumnFacts : public QObject {
    Q_OBJECT

private slots:
    void typesAreKeyedByOidAndModifier();
    void typesSurviveChunkBoundaries();
    void keysAreParsedPerTableAndColumn();
    void aCompositeForeignKeyNamesEveryReferencedColumn();
    void theMarkPrefersPrimaryThenForeignThenUnique();
    void theTooltipNamesTheTypeAndEveryKey();
    void malformedRowsAreSkipped();
    void aComputedColumnGetsATypeButNoKey();
    void theCacheAsksAboutEachTypeAndTableOnce();
    void aTableWithoutKeysIsKnownToHaveNone();
    void aBrowsePageIsDescribedFromItsOwnTable();
};

void TestColumnFacts::typesAreKeyedByOidAndModifier() {
    const auto types = app::parseResultTypes({chunkOf(
        3,
        {{QStringLiteral("1043"), QStringLiteral("36"), QStringLiteral("character varying(32)")},
         {QStringLiteral("1043"), QStringLiteral("-1"), QStringLiteral("character varying")},
         {QStringLiteral("20"), QStringLiteral("-1"), QStringLiteral("bigint")}})});
    QCOMPARE(types.size(), 3);
    QCOMPARE(types.value(app::TypeRef{.oid = 1043, .modifier = 36}),
             QStringLiteral("character varying(32)"));
    QCOMPARE(types.value(app::TypeRef{.oid = 1043, .modifier = -1}),
             QStringLiteral("character varying"));
    QCOMPARE(types.value(app::TypeRef{.oid = 20, .modifier = -1}), QStringLiteral("bigint"));
}

void TestColumnFacts::typesSurviveChunkBoundaries() {
    const auto types = app::parseResultTypes(
        {chunkOf(3, {{QStringLiteral("23"), QStringLiteral("-1"), QStringLiteral("integer")}}),
         chunkOf(3, {{QStringLiteral("3802"), QStringLiteral("-1"), QStringLiteral("jsonb")}})});
    QCOMPARE(types.size(), 2);
    QCOMPARE(types.value(app::TypeRef{.oid = 3802, .modifier = -1}), QStringLiteral("jsonb"));
}

void TestColumnFacts::keysAreParsedPerTableAndColumn() {
    // table, constraint, kind, column, referenced schema, relation, column
    const auto keys = app::parseResultKeys({chunkOf(7,
                                                    {{QStringLiteral("100"),
                                                      QStringLiteral("900"),
                                                      QStringLiteral("f"),
                                                      QStringLiteral("2"),
                                                      QStringLiteral("app"),
                                                      QStringLiteral("customer"),
                                                      QStringLiteral("id")},
                                                     {QStringLiteral("100"),
                                                      QStringLiteral("901"),
                                                      QStringLiteral("p"),
                                                      QStringLiteral("1"),
                                                      null,
                                                      null,
                                                      null},
                                                     {QStringLiteral("100"),
                                                      QStringLiteral("902"),
                                                      QStringLiteral("u"),
                                                      QStringLiteral("3"),
                                                      null,
                                                      null,
                                                      null},
                                                     {QStringLiteral("200"),
                                                      QStringLiteral("903"),
                                                      QStringLiteral("p"),
                                                      QStringLiteral("1"),
                                                      null,
                                                      null,
                                                      null}})});

    QCOMPARE(keys.size(), 2);
    const app::TableKeys& table = keys.value(100);
    QVERIFY(table.value(1).primary);
    QCOMPARE(table.value(1).mark(), KeyMark::Primary);
    QCOMPARE(table.value(2).references, QStringList{QStringLiteral("app.customer(id)")});
    QCOMPARE(table.value(2).mark(), KeyMark::Foreign);
    QVERIFY(table.value(3).unique);
    QCOMPARE(table.value(3).mark(), KeyMark::Unique);
    QCOMPARE(table.value(4).mark(), KeyMark::None);
    QCOMPARE(keys.value(200).value(1).mark(), KeyMark::Primary);
}

void TestColumnFacts::aCompositeForeignKeyNamesEveryReferencedColumn() {
    const auto keys = app::parseResultKeys({chunkOf(7,
                                                    {{QStringLiteral("100"),
                                                      QStringLiteral("900"),
                                                      QStringLiteral("f"),
                                                      QStringLiteral("2"),
                                                      QStringLiteral("app"),
                                                      QStringLiteral("order_line"),
                                                      QStringLiteral("order_id")},
                                                     {QStringLiteral("100"),
                                                      QStringLiteral("900"),
                                                      QStringLiteral("f"),
                                                      QStringLiteral("3"),
                                                      QStringLiteral("app"),
                                                      QStringLiteral("order_line"),
                                                      QStringLiteral("line_no")}})});
    const QString target = QStringLiteral("app.order_line(order_id, line_no)");
    QCOMPARE(keys.value(100).value(2).references, QStringList{target});
    QCOMPARE(keys.value(100).value(3).references, QStringList{target});
}

void TestColumnFacts::theMarkPrefersPrimaryThenForeignThenUnique() {
    app::ColumnKey key;
    key.unique = true;
    QCOMPARE(key.mark(), KeyMark::Unique);
    key.references.append(QStringLiteral("app.customer(id)"));
    QCOMPARE(key.mark(), KeyMark::Foreign);
    key.primary = true;
    QCOMPARE(key.mark(), KeyMark::Primary);
}

void TestColumnFacts::theTooltipNamesTheTypeAndEveryKey() {
    ColumnFacts facts;
    QCOMPARE(app::describeColumn(facts), QString());

    facts.type = QStringLiteral("bigint");
    QCOMPARE(app::describeColumn(facts), QStringLiteral("bigint"));

    facts.key.primary = true;
    QCOMPARE(app::describeColumn(facts), QStringLiteral("bigint \u00b7 primary key"));

    // Both a primary and a foreign key: the mark says primary, the tooltip
    // says both.
    facts.key.references.append(QStringLiteral("app.customer(id)"));
    QCOMPARE(
        app::describeColumn(facts),
        QStringLiteral("bigint \u00b7 primary key \u00b7 foreign key \u2192 app.customer(id)"));

    ColumnFacts foreign;
    foreign.type = QStringLiteral("integer");
    foreign.key.references.append(QStringLiteral("app.customer(id)"));
    QCOMPARE(app::describeColumn(foreign),
             QStringLiteral("integer \u00b7 foreign key \u2192 app.customer(id)"));

    ColumnFacts unique;
    unique.type = QStringLiteral("text");
    unique.key.unique = true;
    QCOMPARE(app::describeColumn(unique), QStringLiteral("text \u00b7 unique"));
}

void TestColumnFacts::malformedRowsAreSkipped() {
    const auto types = app::parseResultTypes(
        {chunkOf(3,
                 {{QStringLiteral("x"), QStringLiteral("-1"), QStringLiteral("bigint")},
                  {QStringLiteral("20"), QStringLiteral("-1"), null}})});
    QVERIFY(types.isEmpty());

    const auto keys = app::parseResultKeys({chunkOf(7,
                                                    {{QStringLiteral("100"),
                                                      QStringLiteral("900"),
                                                      QStringLiteral("pk"),
                                                      QStringLiteral("1"),
                                                      null,
                                                      null,
                                                      null},
                                                     {null,
                                                      QStringLiteral("901"),
                                                      QStringLiteral("p"),
                                                      QStringLiteral("1"),
                                                      null,
                                                      null,
                                                      null}})});
    QVERIFY(keys.isEmpty());
}

void TestColumnFacts::aComputedColumnGetsATypeButNoKey() {
    app::ColumnFactsCache cache;
    const QList<db::ColumnMeta> columns{column(QStringLiteral("id"), 20, -1, 100, 1),
                                        column(QStringLiteral("two"), 23, -1, 0, 0)};
    cache.markAsked(cache.unaskedTypes(columns), cache.unaskedTables(columns));
    cache.addTypes({{app::TypeRef{.oid = 20, .modifier = -1}, QStringLiteral("bigint")},
                    {app::TypeRef{.oid = 23, .modifier = -1}, QStringLiteral("integer")}});
    app::TableKeys keys;
    keys[1].primary = true;
    cache.addKeys({100}, {{100U, keys}});

    const QList<ColumnFacts> facts = cache.factsFor(columns);
    QCOMPARE(facts.size(), 2);
    QCOMPARE(facts.at(0).type, QStringLiteral("bigint"));
    QCOMPARE(facts.at(0).key.mark(), KeyMark::Primary);
    QCOMPARE(facts.at(1).type, QStringLiteral("integer"));
    QCOMPARE(facts.at(1).key.mark(), KeyMark::None);
}

void TestColumnFacts::theCacheAsksAboutEachTypeAndTableOnce() {
    app::ColumnFactsCache cache;
    const QList<db::ColumnMeta> columns{column(QStringLiteral("a"), 20, -1, 100, 1),
                                        column(QStringLiteral("b"), 20, -1, 100, 2),
                                        column(QStringLiteral("c"), 1043, 36, 200, 1),
                                        column(QStringLiteral("d"), 23, -1, 0, 0)};
    const QList<app::TypeRef> types = cache.unaskedTypes(columns);
    const QList<unsigned int> tables = cache.unaskedTables(columns);
    // Distinct pairs and distinct tables; a computed column brings no table.
    QCOMPARE(types.size(), 3);
    QCOMPARE(tables, (QList<unsigned int>{100, 200}));

    cache.markAsked(types, tables);
    // Asked, whether or not answered: a second page asks nothing.
    QVERIFY(cache.unaskedTypes(columns).isEmpty());
    QVERIFY(cache.unaskedTables(columns).isEmpty());

    // A new type modifier is a new question; the table is not.
    const QList<db::ColumnMeta> more{column(QStringLiteral("c"), 1043, 68, 200, 1)};
    QCOMPARE(cache.unaskedTypes(more).size(), 1);
    QVERIFY(cache.unaskedTables(more).isEmpty());

    cache.clear();
    QCOMPARE(cache.unaskedTables(columns).size(), 2);
}

void TestColumnFacts::aTableWithoutKeysIsKnownToHaveNone() {
    app::ColumnFactsCache cache;
    const QList<db::ColumnMeta> columns{column(QStringLiteral("a"), 20, -1, 100, 1)};
    cache.markAsked({}, {100});
    cache.addKeys({100}, {});
    QCOMPARE(cache.factsFor(columns).at(0).key.mark(), KeyMark::None);
    QVERIFY(cache.unaskedTables(columns).isEmpty());
}

void TestColumnFacts::aBrowsePageIsDescribedFromItsOwnTable() {
    const QList<db::ColumnMeta> result{column(QStringLiteral("id"), 20, -1, 100, 1),
                                       column(QStringLiteral("customer_id"), 23, -1, 100, 2),
                                       column(QStringLiteral("code"), 25, -1, 100, 3),
                                       column(QStringLiteral("note"), 25, -1, 100, 4)};
    const QList<app::ColumnInfo> columns{{.name = QStringLiteral("id"),
                                          .type = QStringLiteral("bigint"),
                                          .notNull = true,
                                          .isPrimaryKey = true,
                                          .isUnique = false},
                                         {.name = QStringLiteral("customer_id"),
                                          .type = QStringLiteral("integer"),
                                          .notNull = false,
                                          .isPrimaryKey = false,
                                          .isUnique = false},
                                         {.name = QStringLiteral("code"),
                                          .type = QStringLiteral("text"),
                                          .notNull = false,
                                          .isPrimaryKey = false,
                                          .isUnique = true},
                                         {.name = QStringLiteral("note"),
                                          .type = QStringLiteral("text"),
                                          .notNull = false,
                                          .isPrimaryKey = false,
                                          .isUnique = false}};
    const QList<app::ForeignKeyInfo> keys{{.constraintName = QStringLiteral("fk"),
                                           .column = QStringLiteral("customer_id"),
                                           .referencedSchema = QStringLiteral("app"),
                                           .referencedRelation = QStringLiteral("customer"),
                                           .referencedColumn = QStringLiteral("id"),
                                           .position = 1}};

    const QList<ColumnFacts> facts = app::tableColumnFacts(result, columns, keys);
    QCOMPARE(facts.size(), 4);
    QCOMPARE(app::describeColumn(facts.at(0)), QStringLiteral("bigint \u00b7 primary key"));
    QCOMPARE(app::describeColumn(facts.at(1)),
             QStringLiteral("integer \u00b7 foreign key \u2192 app.customer(id)"));
    QCOMPARE(app::describeColumn(facts.at(2)), QStringLiteral("text \u00b7 unique"));
    QCOMPARE(app::describeColumn(facts.at(3)), QStringLiteral("text"));
}

QTEST_GUILESS_MAIN(TestColumnFacts)
#include "tst_columnfacts.moc"
